// Sample JavaScript file for w+.
'use strict';

const config = { port: 8080, hosts: ['a', 'b'], debug: false, ratio: 0.5, nothing: null };

/* A block
   comment */
export async function load(url, { retries = 3 } = {}) {
  for (let i = 0; i < retries; i++) {
    try {
      const response = await fetch(`${url}?try=${i}`);
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      return await response.json();
    } catch (error) {
      console.warn("Versuch fehlgeschlagen:", error?.message ?? error);
    }
  }
  return /^\d+$/.test(String(config.port)) ? config : undefined;
}

class Counter {
  #count = 0;
  increment = () => ++this.#count;
}

export default new Counter();
