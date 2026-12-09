#!/usr/bin/env node
// Run a irukac --wasm module: node wasm/run.js program.wasm
// Provides the six "iruka" print imports; decodes strings from memory.
const fs = require("fs");
const bytes = fs.readFileSync(process.argv[2]);
let mem;
const text = (p, n) => Buffer.from(mem.buffer, p, n).toString("utf8");
const iruka = {
    println_int: v => console.log(v | 0),
    print_int: v => process.stdout.write(String(v | 0)),
    println_bool: v => console.log(v ? "true" : "false"),
    print_bool: v => process.stdout.write(v ? "true" : "false"),
    println_str: (p, n) => console.log(text(p, n)),
    print_str: (p, n) => process.stdout.write(text(p, n)),
};
WebAssembly.instantiate(bytes, { iruka }).then(({ instance }) => {
    mem = instance.exports.memory;
    instance.exports.main();
}).catch(err => { console.error(String(err)); process.exit(1); });
