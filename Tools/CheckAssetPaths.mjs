/* Copyright (c) 2026 DIVIDE-Studio */
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { posix } from "node:path";

const root = execFileSync("git", ["rev-parse", "--show-toplevel"], { encoding: "utf8" }).trim();
const tracked = execFileSync("git", ["ls-files", "-z"], { cwd: root, encoding: "utf8" }).split("\0").filter(Boolean);
const assets = new Set(tracked.filter(file => /^assets\//i.test(file)));
const assetsByLowercase = new Map([...assets].map(file => [file.toLowerCase(), file]));
const failures = new Set();
const modelExtensions = new Set([...assets].filter(file => file.startsWith("assets/models/")).map(file => posix.extname(file)));
// Third-party trees keep the upstream spelling of their folders, so their licence links and model references stay valid.
const vendoredTrees = ["assets/models/glTF-Sample-Assets/"];
const shaderRoot = "assets/shaders/glsl";
const shaderAtomDirectories = new Map([
    [".cmn", "common"],
    [".comp", "computeatoms"],
    [".frag", "fragmentatoms"],
    [".geom", "geometryatoms"],
    [".mesh", "meshatoms"],
    [".task", "taskatoms"],
    [".tesc", "tessellationcatoms"],
    [".tese", "tessellationeatoms"],
    [".vert", "vertexatoms"],
]);
const shaderSourceExtensions = new Set([...shaderAtomDirectories.keys(), ".glsl"]);
let references = 0;

function checkReference(source, directory, name) {
    const target = posix.join(directory, name.trim());
    ++references;
    if (!assets.has(target)) {
        const caseInsensitiveMatch = assetsByLowercase.get(target.toLowerCase());
        failures.add(caseInsensitiveMatch
            ? source + " references asset with incorrect casing " + target + "; tracked path is " + caseInsensitiveMatch
            : source + " references missing asset " + target);
    }
}

function checkShaderIncludes(file, source) {
    for (const [index, line] of source.split(/\r?\n/).entries()) {
        if (!/^\s*#\s*include(?=$|\s|["<])/.test(line)) {
            continue;
        }
        const match = line.match(/^\s*#\s*include\s+(["<])([^">]+)([">])[ \t]*(?:(?:\/\/.*)|(?:\/\*(?:[^*]|\*(?!\/))*\*\/[ \t]*))?$/);
        const location = file + ":" + (index + 1);
        if (!match || !match[2].trim() || (match[1] === "\"" ? match[3] !== "\"" : match[3] !== ">")) {
            failures.add(location + " has an invalid shader include: " + line.trim());
            continue;
        }

        const include = match[2].trim();
        const directory = shaderAtomDirectories.get(posix.extname(include));
        if (!directory) {
            failures.add(location + " uses unsupported shader atom include " + include);
            continue;
        }

        checkReference(location, posix.join(shaderRoot, directory), include);
    }
}

for (const file of assets) {
    if (file.endsWith(".import.xml") && !assets.has(file.slice(0, -".import.xml".length))) {
        failures.add("Import settings have no matching model " + file);
    }
    const vendored = vendoredTrees.some(tree => file.startsWith(tree));
    if (!vendored && (posix.dirname(file) !== posix.dirname(file).toLowerCase() || posix.extname(file) !== posix.extname(file).toLowerCase())) {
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
    if (file.startsWith("Source/") && !file.includes("/ThirdParty/") && /\.(cpp|h|inl)$/.test(file)) {
        const code = readFileSync(posix.join(root, file), "utf8");
        if (!file.includes("/UnitTests/")) {
            for (const match of code.matchAll(/"([^"\r\n/]+\.glsl)"/gi)) {
                checkReference(file, shaderRoot, match[1]);
            }
        }
        for (const match of code.matchAll(/^\s*#\s*include\s+"([^"\r\n]+)"/gm)) {
            const target = posix.normalize(posix.join(posix.dirname(file), match[1]));
            if (target.toLowerCase().startsWith("assets/")) {
                checkReference(file, posix.dirname(file), match[1]);
            }
        }
    }

    if (file.startsWith(shaderRoot + "/") && shaderSourceExtensions.has(posix.extname(file))) {
        checkShaderIncludes(file, readFileSync(posix.join(root, file), "utf8"));
    }
}

for (const failure of failures) console.error(failure);
console.log("Checked", assets.size, "asset paths and", references, "scene model, texture, shader and shader atom references.");
process.exitCode = failures.size ? 1 : 0;
