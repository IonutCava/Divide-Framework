/* Copyright (c) 2026 DIVIDE-Studio */
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { posix } from "node:path";

const root = execFileSync("git", ["rev-parse", "--show-toplevel"], { encoding: "utf8" }).trim();
const tracked = execFileSync("git", ["ls-files", "-z"], { cwd: root, encoding: "utf8" }).split("\0").filter(Boolean);
const assets = new Set(tracked.filter(file => /^assets\//i.test(file)));
const failures = new Set();
const modelExtensions = new Set([...assets].filter(file => file.startsWith("assets/models/")).map(file => posix.extname(file)));
let references = 0;

function checkReference(source, directory, name) {
    const target = posix.join(directory, name.trim());
    ++references;
    if (!assets.has(target)) {
        failures.add(source + " references missing asset " + target);
    }
}

for (const file of assets) {
    if (file.endsWith(".import.xml") && !assets.has(file.slice(0, -".import.xml".length))) {
        failures.add("Import settings have no matching model " + file);
    }
    if (posix.dirname(file) !== posix.dirname(file).toLowerCase() || posix.extname(file) !== posix.extname(file).toLowerCase()) {
        failures.add("Mixed-case asset path " + file);
    }
}

for (const file of tracked) {
    if (file.startsWith("Projects/") && file.endsWith(".xml")) {
        const xml = readFileSync(posix.join(root, file), "utf8");
        for (const [, model] of xml.matchAll(/<model>([^<]+)<\/model>/g)) {
            if (modelExtensions.has(posix.extname(model).toLowerCase())) {
                checkReference(file, "assets/models", model);
            }
        }
        for (const match of xml.matchAll(/<name>([^<]+)<\/name>\s*<path>([^<]+)<\/path>/g)) {
            const directories = match[2].split(",").map(value => value.trim());
            if (!/^assets\//i.test(directories[0])) continue;
            const names = match[1].split(",");
            for (const [index, name] of names.entries()) {
                checkReference(file, directories[index] ?? directories[0], name);
            }
        }
    }
    if (file.startsWith("Source/") && !file.includes("/ThirdParty/") && !file.includes("/UnitTests/") && /\.(cpp|h|inl)$/.test(file)) {
        const code = readFileSync(posix.join(root, file), "utf8");
        for (const match of code.matchAll(/"([^"\r\n/]+\.glsl)"/gi)) {
            checkReference(file, "assets/shaders/glsl", match[1]);
        }
    }
}

for (const failure of failures) console.error(failure);
console.log("Checked", assets.size, "asset paths and", references, "scene model, texture and shader references.");
process.exitCode = failures.size ? 1 : 0;
