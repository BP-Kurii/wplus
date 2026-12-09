"""Sample module with tricky but valid constructs.

It mentions brackets ( [ { and quotes ' " inside a docstring.
"""
import asyncio
import functools
import re
from dataclasses import dataclass, field

# (unclosed bracket in a comment
# also "an unclosed quote and a ] bracket

PATTERN = re.compile(r"\(\d+\)")
RAW = r"\(" + r"[\]]" + r'\''
BLOB = b"bytes (with) [brackets] \x00\xff"
HASHED = "a # is not a comment here"
TEMPLATE = "{{literal}} and {{{{double}}}}"


def timed(func):
    @functools.wraps(func)
    def wrapper(*args, **kwargs):
        return func(*args, **kwargs)
    return wrapper


@dataclass
class Item:
    name: str
    tags: list = field(default_factory=list)
    attrs: dict = field(default_factory=dict)

    def describe(self, width=12):
        d = {"k": "value", 'q': "it's"}
        x = 3.14159
        w = width
        parts = [
            f"{d['k']}",
            f"{x!r:>{w}}",
            f'{d["k"]!s} ({self.name})',
            f"{x:{w}.{2}f}",
            f"{'nested' + "x"}" if False else "plain",
            "{{literal}}",
            f"{{literal}} {self.name}",
        ]
        return ", ".join(parts)


DOC = """Triple quoted with ( [ { and " and ' quotes
and even a "" pair and a # sign
"""

DOC2 = '''Another one with """ inside and ) closing'''


@timed
def build(values):
    squares = {
        n: n * n
        for n in values
        if n % 2 == 0
    }
    names = [
        str(n).upper()
        for n in values
        if n is not None
    ]
    total = sum(1 for _ in values) + \
        len(names) + \
        len(squares)
    double = lambda v: (v * 2, [v], {v})
    return total, double(total), squares, names


def classify(command):
    match command.split():
        case ["go", direction]:
            return f"going {direction}"
        case ["stop" | "halt"]:
            return "stopping"
        case [("a" | "b") as first, *rest]:
            return f"{first}{rest}"
        case {"key": value} if value > 0:
            return "mapping"
        case _:
            return "unknown"


def walrus(data):
    if (n := len(data)) > 3:
        print(f"too long ({n})")
    result = [y for x in data if (y := x * 2) > 2]
    return result


async def fetch(delay, label="x"):
    await asyncio.sleep(delay)
    return {
        "label": label,
        "items": [1, 2,
                  3, 4],
    }


async def main():
    results = await asyncio.gather(
        fetch(0.1),
        fetch(0.2, label="y"),
    )
    async with asyncio.Lock():
        for r in results:
            print(r["label"], end="\n")
    item = Item("demo", tags=["a", "b"])
    print(item.describe())
    print(classify("go north"), walrus([1, 2, 3, 4]))
    print(build([1, 2, 3, 4]))


if __name__ == "__main__":
    asyncio.run(main())
