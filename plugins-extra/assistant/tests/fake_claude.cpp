// Stands in for Claude Code in tst_assistant: reads one JSON line per question
// (--input-format stream-json) until its input ends and answers each as `claude -p
// --output-format stream-json` does, with the question, the session, the arguments, the
// number of the question and its process id in the answer's text. "FAIL" in a question: an
// error on standard error and exit code 3, no result. Its environment variable
// ENABLE_CLAUDEAI_MCP_SERVERS goes into the answer too.
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <string>

#ifdef _WIN32
#  include <process.h>
#  define getpid _getpid
#else
#  include <unistd.h>
#endif

namespace {

// The "content" of a user line, its JSON escapes undone (only those QJsonDocument writes).
std::string content(const std::string &line)
{
    const std::string key = "\"content\":\"";
    const size_t start = line.find(key);
    if (start == std::string::npos)
        return {};
    std::string out;
    for (size_t i = start + key.size(); i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"')
            break;
        if (c == '\\' && i + 1 < line.size()) {
            const char next = line[++i];
            out += next == 'n' ? '\n' : next == 't' ? '\t' : next == 'r' ? '\r' : next;
            continue;
        }
        out += c;
    }
    return out;
}

std::string escaped(const std::string &text)
{
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out += c;
        }
    }
    return out;
}

void delta(const std::string &text)
{
    std::cout << R"({"type":"stream_event","event":{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":")"
              << escaped(text) << R"("}},"session_id":"s1","parent_tool_use_id":null})" << '\n'
              << std::flush;
}

} // namespace

int main(int argc, char **argv)
{
    std::string args;
    std::string session = "none";
    for (int i = 1; i < argc; ++i) {
        args += std::string(i > 1 ? " " : "") + argv[i];
        const std::string arg = argv[i];
        if ((arg == "--session-id" || arg == "--resume") && i + 1 < argc)
            session = arg + "=" + argv[i + 1];
    }
    const char *connectors = std::getenv("ENABLE_CLAUDEAI_MCP_SERVERS");
    int number = 0;
    std::string line;
    while (std::getline(std::cin, line)) {
    const std::string question = content(line);
    ++number;
    if (question.find("FAIL") != std::string::npos) {
        std::cerr << "Not logged in. Run claude /login." << std::endl;
        return 3;
    }
    std::cout << R"({"type":"system","subtype":"init","session_id":"s1","tools":[]})" << '\n';
    std::cout << R"({"type":"stream_event","event":{"type":"message_start","message":{"content":[]}},"session_id":"s1","parent_tool_use_id":null})" << '\n';
    delta("Q=" + question);
    std::cout << R"({"type":"assistant","message":{"content":[{"type":"text","text":"ignored"},{"type":"tool_use","id":"t1","name":"Read","input":{"file_path":"src/a.cpp"}}]},"session_id":"s1","parent_tool_use_id":null})" << '\n';
    // A sub-agent's text is not the answer.
    std::cout << R"({"type":"stream_event","event":{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"SUBAGENT"}},"session_id":"s1","parent_tool_use_id":"t9"})" << '\n';
    std::cout << R"({"type":"stream_event","event":{"type":"message_start","message":{"content":[]}},"session_id":"s1","parent_tool_use_id":null})" << '\n';
    delta("S=" + session + " N=" + std::to_string(number) + " P=" + std::to_string(getpid())
          + " C=" + (connectors ? connectors : "unset") + " A=" + args);
    std::cout << R"({"type":"rate_limit_event","rate_limit_info":{"status":"allowed","rateLimitType":"five_hour","unifiedWindows":{"five_hour":{"utilization":0.48}}}})" << '\n';
    std::cout << R"({"type":"result","subtype":"success","is_error":false,"stop_reason":"end_turn","session_id":"s1","result":"..."})" << '\n'
              << std::flush;
    }
    return 0;
}
