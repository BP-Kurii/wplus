#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace wplus {

// How much stack a recursive reader of foreign input (a parser, an interpreter) has used since
// it started. Counting nesting levels alone is not enough: a level costs a few hundred bytes in
// a Linux release build and several kilobytes in an MSVC debug build, and threads have 8 MB on
// Linux but 1 MB on Windows (the GUI thread and Qt's workers). So the readers stop with "nested
// too deeply" when either their level limit or this budget is reached.
class StackBudget
{
public:
    // Well below 1 MB: the thread may be deep in other calls already when the reader starts.
    static constexpr std::size_t kBudget = 256 * 1024;

    StackBudget()
        : m_start(here())
    {
    }
    bool exhausted() const
    {
        const std::uintptr_t now = here();
        const std::uintptr_t used = now < m_start ? m_start - now : now - m_start; // stacks grow down on our platforms
        return used > kBudget;
    }

private:
    static std::uintptr_t here()
    {
#if defined(_MSC_VER)
        return reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
#else
        return reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#endif
    }

    std::uintptr_t m_start;
};

} // namespace wplus
