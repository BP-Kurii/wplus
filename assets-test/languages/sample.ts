// Sample module: tricky but valid TypeScript.
// A comment with brackets ( [ { and a quote ' that never closes
/* block comment with ) ] } and "quotes" and // slashes */

type Id = string | number;
type Grid = Map<string, Array<number>>;
type Handler<T> = (value: T, index: number) => void;
type EventName = `on${Capitalize<"click" | "hover">}`;
type Route = `/api/${string}/${number}`;

interface Named {
  readonly name: string;
  nick?: string;
  [extra: string]: unknown;
}

interface Repository<T extends Named, K = Id> {
  find(key: K): T | undefined;
  all(): ReadonlyArray<T>;
}

enum Color {
  Red = "red",
  Green = "green",
  Blue = 3,
}

const enum Flag {
  None = 0,
  Read = 1 << 0,
  Write = 1 << 1,
}

function isNamed(x: unknown): x is Named {
  return typeof x === "object" && x !== null && "name" in x;
}

function assertString(x: unknown): asserts x is string {
  if (typeof x !== "string") {
    throw new Error("not a string (" + typeof x + ")");
  }
}

const identity = <T,>(x: T): T => x;
const pair = <A, B>(a: A, b: B): [A, B] => [a, b];

function log(): ClassDecorator {
  return (target) => {
    console.log(`decorated ${(target as Function).name}`);
  };
}

function track(_t: object, key: string, desc: PropertyDescriptor) {
  const original = desc.value;
  desc.value = function (...args: unknown[]) {
    return original.apply(this, args);
  };
  return desc;
}

@log()
class Store<T extends Named> implements Repository<T> {
  private items = new Map<Id, T>();

  constructor(private readonly label: string = "store") {}

  get size(): number {
    return this.items.size;
  }

  add(item: T, key: Id = item.name): this {
    this.items.set(key, item);
    return this;
  }

  @track
  find(key: Id): T | undefined {
    return this.items.get(key);
  }

  all(): ReadonlyArray<T> {
    return Array.from(this.items.values());
  }
}

const re = /\(\d+\)|[/]+|^\s*\{/g;
const cleaned = "(1) // {".replace(/[)(]/g, "");
const half = (cleaned.length + 1) / 2 / 3;
const text = `value ${half > 1 ? `big ${"}"}` : "small"} done`;

const grid: Grid = new Map<string, Array<number>>();
grid.set("a", [1, 2, 3]);
const total = (grid.get("a") ?? []).reduce((s, n) => s + n, 0);

const handler: Handler<Array<Map<string, number>>> = (v, i) => {
  console.log(v.length + i);
};

async function load<T>(url: string, parse: (s: string) => T): Promise<T> {
  const res = await fetch(url);
  return parse(await res.text());
}

declare module "virtual" {
  export function hello(name: string): string;
}

namespace Util {
  export const PI = 3.14;
  export function area(r: number): number {
    return PI * r ** 2;
  }
}

const store = new Store<Named>("main").add({ name: "x", extra: 1 });
console.log(store.size, Color.Red, Flag.Read | Flag.Write, total, text, re);
console.log(identity<string>("a"), pair(1, "b"), Util.area(2), handler);
