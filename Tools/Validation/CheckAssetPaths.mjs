/* Copyright (c) 2026 DIVIDE-Studio */
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { posix } from "node:path";

const root = execFileSync("git", ["rev-parse", "--show-toplevel"], { encoding: "utf8" }).trim();
const tracked = execFileSync("git", ["ls-files", "-z"], { cwd: root, encoding: "utf8" }).split("\0").filter(Boolean);
const assets = new Set(tracked.filter(file => file.startsWith("Assets/")));
const assetsByLowercase = new Map([...assets].map(file => [file.toLowerCase(), file]));
const failures = new Set();
const rootFolders = new Set([".agents", ".claude", ".github", "Assets", "Config", "Docs", "Projects", "Source", "Tools"]);
const structuralRoots = new Set(["Config", "Docs", "Source", "Tools"]);
const paths = new Map();
for (const file of tracked) {
    const parts = file.split("/");
    if (parts.length > 1 && !rootFolders.has(parts[0])) {
        failures.add("Unexpected root folder " + parts[0]);
    }
    if (/^(?:imgui\.ini|.*\.(?:bak|log|obj\.tmp))$/i.test(file)) {
        failures.add("Tracked runtime output " + file);
    }
    if (parts.length === 3 && parts[0] === "Projects" && parts[2].toLowerCase() === "config.xml" && parts[2] !== "config.xml") {
        failures.add("Project Manager expects lowercase config.xml in " + parts[1]);
    }
    if (parts.length > 2 && structuralRoots.has(parts[0]) && !/^[A-Z][A-Za-z0-9]*$/.test(parts[1])) {
        failures.add("Unexpected structural directory spelling " + parts.slice(0, 2).join("/"));
    }
    // A directory spelling can collide even if none of its files share a name.
    for (let length = 1; length <= parts.length; ++length) {
        const path = parts.slice(0, length).join("/");
        const key = path.toLowerCase();
        const existing = paths.get(key);
        if (existing && existing !== path) failures.add("Path collision between " + path + " and " + existing);
        paths.set(key, path);
    }
}

for (const required of [
    "Config/Config.xml", "Config/KeyBindings.xml", "Config/Editor/Editor.xml", "Config/Editor/ImGui.ini",
    ".agents/skills/divide-framework/SKILL.md", ".claude/skills/divide-framework/SKILL.md",
    ".github/skills/divide-build-test/SKILL.md", ".github/skills/divide-smoke/SKILL.md",
]) {
    if (paths.get(required.toLowerCase()) !== required) failures.add("Missing or incorrectly cased input " + required);
}

function checkLinks(file) {
    const markdown = readFileSync(posix.join(root, file), "utf8");
    for (const [, link] of markdown.matchAll(/\]\(([^)\s]+)\)/g)) {
        if (/^(?:[a-z]+:|#|\/\/)/i.test(link)) continue;
        const path = decodeURIComponent(link.split(/[?#]/, 1)[0]);
        const target = posix.join(posix.dirname(file), path).replace(/\/$/, "");
        if (target !== "." && paths.get(target.toLowerCase()) !== target) {
            failures.add(file + " references missing or incorrectly cased path " + target);
        }
    }
}

const modelExtensions = new Set([...assets].filter(file => file.startsWith("Assets/Models/")).map(file => posix.extname(file)));
// Only the structural layer is ours to rename. Imported files and their internal references keep their spelling.
const assetFolders = new Set([
    "Decals", "GUI", "Icons", "Localisation", "MiscImages", "Models", "Music", "Shaders", "Sounds", "Terrain", "Textures",
]);
const shaderRoot = "Assets/Shaders/glsl";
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
    if (!assetFolders.has(file.split("/")[1])) {
        failures.add("Unexpected asset directory in " + file);
    }
}

const xmlEntities = { lt: "<", gt: ">", quot: "\"", apos: "'", amp: "&" };
const decodeXml = text => text.replace(/&(?:#x([\da-f]+)|#(\d+)|(lt|gt|quot|apos|amp));/gi, (_, hex, decimal, name) =>
    name ? xmlEntities[name.toLowerCase()] : String.fromCodePoint(parseInt(hex ?? decimal, hex ? 16 : 10)));

// Matches the launcher: project keys ignore case, scene keys do not, and CDATA is literal.
function readIcon(xml, ignoreCase) {
    const raw = xml.match(new RegExp("<Icon(?:\\s[^>]*)?(?<!/)>([\\s\\S]*?)</Icon\\s*>", ignoreCase ? "i" : ""))?.[1] ?? "";
    const cdata = raw.match(/^\s*<!\[CDATA\[([\s\S]*?)\]\]>/);
    return (cdata ? cdata[1] : decodeXml(raw.split("<", 1)[0])).trim();
}

let models = 0;
let shaders = 0;
for (const file of tracked) {
    if (file.endsWith(".md") && (!file.includes("/") || /^(Docs|\.agents|\.claude|\.github)\//.test(file))) {
        checkLinks(file);
    }
    if (file.startsWith("Tools/") && file.endsWith(".cpp")) {
        const code = readFileSync(posix.join(root, file), "utf8");
        for (const [, include] of code.matchAll(/^\s*#\s*include\s+"(\.\.\/[^"]+)"/gm)) {
            const target = posix.join(posix.dirname(file), include);
            if (paths.get(target.toLowerCase()) !== target) failures.add(file + " has a broken include " + include);
        }
    }
    if (file.startsWith("Projects/") && file.endsWith(".xml")) {
        const xml = readFileSync(posix.join(root, file), "utf8").replace(/<!--[\s\S]*?-->/g, "");
        if (/^Projects\/[^/]+\/config\.xml$/.test(file)) {
            const project = posix.dirname(file);
            const startup = xml.match(/<startupScene>([^<]+)<\/startupScene>/)?.[1].trim();
            if (startup) {
                const scene = posix.join(project, "Scenes", startup);
                for (const target of [scene, scene + ".xml"]) {
                    if (paths.get(target.toLowerCase()) !== target) failures.add(file + " cannot launch " + target);
                }
            }
        }
        // Launcher images are relative to the project folder, or to the scene's folder for a scene file.
        const iconRoot = /^Projects\/[^/]+\/Scenes\/[^/]+\.xml$/.test(file) ? file.slice(0, -4)
            : /^Projects\/[^/]+\/config\.xml$/.test(file) ? posix.dirname(file) : null;
        const icon = iconRoot && readIcon(xml, file.endsWith("/config.xml") && !file.includes("/Scenes/"));
        if (icon) {
            const target = posix.normalize(posix.join(iconRoot, icon));
            if (paths.get(target.toLowerCase()) !== target) failures.add(file + " has a missing or misspelt icon " + icon);
        }
        for (const [, model] of xml.matchAll(/<model>([^<]+)<\/model>/g)) {
            if (modelExtensions.has(posix.extname(model).toLowerCase())) {
                ++models;
                checkReference(file, "Assets/Models", model);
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
        ++shaders;
        checkShaderIncludes(file, readFileSync(posix.join(root, file), "utf8"));
    }
}

if (!models || !shaders) failures.add("No model references or shader sources were checked.");
for (const failure of failures) console.error(failure);
console.log("Checked", assets.size, "asset paths and", references, "scene model, texture, shader and shader atom references.");
process.exitCode = failures.size ? 1 : 0;
