// Sample module: tricky but valid JavaScript (no JSX).
// A comment with brackets ( [ { and a quote ' that never closes
/* block comment with ) ] } and "quotes" and // slashes */
'use strict';

const NOTE = "this string has /* inside and */ too";
const OTHER = 'and a // double slash, plus a "quote"';

const reParens = /\(\d+\)/g;
const reSlash = /[/]+/;
const reBrace = /^\s*\{/;

function strip(x) {
  return x.replace(/[)(]/g, "");
}

function math(a, b, c, x) {
  const q = a / b / c;
  const h = (x + 1) / 2;
  const r = x / 2 / 3;
  const arr = [4, 2][0] / 2;
  return q + h + r + arr;
}

const user = { name: "Ann", address: { city: "Bonn", zip: null }, tags: ["a", "b"] };
const { name, address: { city }, tags: [first, ...others] } = user;
const zip = user?.address?.zip ?? "n/a";
const call = user.missing?.(1, 2);

const greet = (who = "world") => `Hello, ${who}!`;
const nested = (a, b) => `outer ${a > b ? `inner ${a - b}` : "none"} and ${"}"} end`;
const braces = `literal { brace } and ${ {k: "v"}.k } and ${'quote"s'} and ${`deep ${1 + (2 * 3)}`}`;

class Counter {
  #count = 0;
  static instances = 0;

  constructor(start = 0) {
    this.#count = start;
    Counter.instances++;
  }

  get value() {
    return this.#count;
  }

  set value(v) {
    if (typeof v !== "number") {
      throw new TypeError("expected number (got " + typeof v + ")");
    }
    this.#count = v;
  }

  increment(step = 1) {
    this.#count += step;
    return this;
  }

  toString() {
    return `Counter(${this.#count})`;
  }
}

const config = {
  "key with spaces": 1,
  nested: { list: [1, 2, 3], fn() { return "}"; } },
  [`computed${1 + 1}`]: true,
  async load() {
    return await Promise.resolve({ ok: true });
  },
};

async function fetchAll(urls) {
  const results = [];
  for (const url of urls) {
    try {
      const res = await fetch(url);
      results.push(await res.json());
    } catch (err) {
      console.error(`failed ${url}: ${err.message}`);
    } finally {
      results.push(null);
    }
  }
  return results;
}

const pipeline = [1, 2, 3, 4]
  .map((n) => n * 2)
  .filter((n) => n > 2)
  .reduce((acc, n) => acc + n, 0);

label: for (let i = 0; i < 3; i++) {
  for (let j = 0; j < 3; j++) {
    if (j === 1) continue label;
    if (i === 2) break label;
  }
}

switch (typeof NOTE) {
  case "string":
    console.log(greet(name), nested(2, 1), braces);
    break;
  default:
    console.log("other");
}

const counter = new Counter(5).increment().increment(2);
console.log(String(counter), counter.value, strip("(a)(b)"), math(8, 2, 2, 5));
console.log(pipeline, city, first, others, zip, call, config, reParens, reSlash, reBrace);
