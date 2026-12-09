// Sample: tricky but valid Swift.
// A comment with brackets ( [ { and a quote " that never closes
/* block comment with ) ] } /* nested block */ still comment */
import Foundation

#if os(macOS)
let platform = "mac"
#elseif os(Linux)
let platform = "linux"
#else
let platform = "other"
#endif

protocol Describable {
    var summary: String { get }
    func describe(prefix: String) -> String
}

enum Token {
    case number(Int)
    case text(String, quoted: Bool)
    case pair(left: Int, right: Int)
    case end
}

extension Token: Describable {
    var summary: String {
        switch self {
        case .number(let n):
            return "number \(n)"
        case .text(let s, let quoted) where quoted:
            return "quoted \"\(s)\""
        case .text(let s, _):
            return "text \(s)"
        case let .pair(l, r):
            return "pair (\(l), \(r))"
        case .end:
            return "end"
        }
    }

    func describe(prefix: String = "> ") -> String {
        return prefix + summary
    }
}

struct Stack<Element> {
    private var items: [Element] = []

    mutating func push(_ item: Element) {
        items.append(item)
    }

    mutating func pop() -> Element? {
        return items.popLast()
    }

    var count: Int { items.count }
}

class Account {
    var balance: Double
    let owner: String

    init(owner: String, balance: Double = 0) {
        self.owner = owner
        self.balance = balance
    }

    func withdraw(_ amount: Double) throws {
        guard amount <= balance else {
            throw NSError(domain: "bank", code: 1)
        }
        balance -= amount
    }
}

let a = 3
let b = 4
let d: [String: String] = ["k": "value"]
let line = "sum \(a + (b * 2)) and \(d["k"] ?? "x") and \("nested \("deep")")"
let escaped = "tab\t quote\" backslash\\ brace { paren ( "

let block = """
    Multi-line with "quotes" and (brackets) [here]
    and interpolation \(a + b) plus a "" pair
    """

let numbers = [5, 3, 8, 1]
let sorted = numbers.sorted { $0 > $1 }
let doubled = numbers.map { (n: Int) -> Int in
    return n * 2
}
let total = numbers.reduce(0) { acc, n in acc + n }

func repeatTask(times: Int, _ body: (Int) -> Void) {
    for i in 0..<times {
        body(i)
    }
}

repeatTask(times: 2) { index in
    print("run \(index)")
}

func lookup(_ key: String?) -> String {
    if let key = key, !key.isEmpty {
        return d[key] ?? "missing"
    }
    guard let fallback = d["k"] else {
        return "none"
    }
    return fallback
}

func fetch<T: Comparable>(_ values: [T]) -> T? {
    var best: T?
    for v in values {
        if best == nil || v > best! {
            best = v
        }
    }
    return best
}

var stack = Stack<Int>()
stack.push(1)
let account = Account(owner: "Ann", balance: 10)
do {
    try account.withdraw(5)
} catch {
    print("failed: \(error)")
}
print(Token.pair(left: 1, right: 2).describe(), line, escaped, block)
print(sorted, doubled, total, lookup("k"), fetch(numbers) ?? 0, platform, stack.count)
