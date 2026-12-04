<!-- Copyright (c) 2026 DIVIDE-Studio -->

# XML property_tree removal plan

Replace `boost::property_tree` with pugixml, a read and write XML library in the vcpkg tree with no runtime dependencies, then remove `boost-property-tree` from `vcpkg.json`. Expat is parse-only, so it cannot be the read and write backend alone. Scene, config, key binding, and editor XML keep the same bytes on save for the 639 XML files in the repo, so scene diffs stay meaningful and players see no change. Maintainers get one thin XML module in `Source/Utility` with no Boost dependency. Four PRs run in order. They are PR-0 contract and baseline, PR-1 XML utility, PR-2 type flip, and PR-3 Boost removal.

## How to read this

One box is one unit of work. Every box names the evidence that checks it. A nested box is a sub-step of the box above it. Check a box only when its evidence exists, a file, a log line, a screenshot, a test run, or a SHA. The body is a how-to. The appendices explain and record.

The program runs `playbooks/autopilot-stack.md`. The operator lands the PRs bottom-up, because PR-2 touches about 50 files and needs human review before merge. No PR here changes an interaction, so none is review-gated.

Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

## Program checklist

### Arm the program

- [ ] State the protocol and this plan to the operator, then stop. Start execution only on the operator's explicit go.
- [ ] Read these from trunk at program start. Re-read them at every tick. This repository's trunk is `origin/master`, not `origin/main`.
  - [ ] `git show origin/master:docs/decisions/README.md`
  - [ ] `git show origin/master:docs/architecture/scene-loading.md`
  - [ ] `git show origin/master:docs/architecture/memory.md`
  - [ ] `git show origin/master:AGENTS.md`
- [ ] On the operator's go, arm the audit tick as `/loop 1h` with the tick prompt below. Never leave the cadence to memory.
- [ ] Use this tick prompt, verbatim. "Re-read the execution playbook from trunk. Audit the operation against it and fix drift in this tick. Probe every active lane and judge progress by side effects only. Stand down a stuck lane and dispatch its replacement now. Then post a short status message to the operator in chat only when the audit found a tracked change that no earlier status message reported, such as a PR opened, a code-ready head, a round launched or closed, a verdict, a merge, a stuck agent and the action taken, a blocker added or cleared, or a decision only the operator can make. Name every such change and nothing else. Do not repeat a table, the merged list, or an unchanged blocker. If the audit found none, end the turn with no reply text. Either way, log this tick's row in your decision trail. The row names the items reported, or none."
- [ ] On the operator's hold or stand-down, send every owner a zero-writes order at once.

### Spawn owners

- [ ] Spawn one owner per PR with the full lifecycle the execution playbook names.
- [ ] Follow this dependency graph. Each PR stacks on the one above it.
  - [ ] PR-0 starts first and branches from `origin/master`.
  - [ ] PR-1 after PR-0.
  - [ ] PR-2 after PR-1.
  - [ ] PR-3 after PR-2.
- [ ] Hold the file boundaries. PR-0 touches only docs and the fixture directory. PR-1 touches the new XML files, their test, `vcpkg.json`, and `Source/CMakeHelpers/ImportPackages.cmake`. PR-2 touches the engine and test files named in its section. PR-3 touches `vcpkg.json`, the PCH, and docs.
- [ ] Hold the review gate. No PR is review-gated.

### PR mechanics, for every PR

- [ ] Resolve the forge once. Default to `gh`. Record any fallback to `gh`.
- [ ] Open the PR ready, never draft, per **Opening a PR**. Stack each child on its parent branch and target that branch.
- [ ] Run the repo's build and tests once before the PR-facing push. Push with hooks on.
- [ ] Run `/deslop` before each commit and `/no-comments` before review.
- [ ] Triage every Bugbot and security-reviewer comment per `references/bugbot-triage.md`.
- [ ] Rebase onto current `origin/master` before the code-ready report and babysit. Keep that merge base in fix rounds.

### Verdict and merge, for every PR

- [ ] A full swarm runs once, at the code-ready head. It has one gate lane, the ten live lanes from the PR's **Verify, live** block, the perf lane from its **Verify, perf** block, and two or more audit lanes. Each audit lane has its own focus and reads the diff and the receipts without trusting the PR body. The root audits the receipts before the verdict.
- [ ] A separate reviewer agent, not the owner, reviews the diff. Reviewers must name a concrete failure scenario for each finding.
- [ ] Judge every finding by the execution playbook's blocking rule. The verdict is clean when none blocks.
- [ ] The root appends the PR to the stack, and the operator lands it bottom-up after the patch-id check in `playbooks/shipping.md`.

### Boot recipe, for every live lane

Each live lane runs at the PR head on a clean checkout. Drive the surface through `control-cli` from `cursor-team-kit`.

- [ ] `git fetch origin <head-branch> && git checkout <head SHA>`.
- [ ] Build the Debug preset from `CMakePresets.json` for the editor target, then the smoke target the lane needs.
- [ ] Start the surface. On Windows, run `Tools/FrameworkSmokeTest.ps1` with the relevant `-Project` and `-Scene`. On Linux and macOS, run `Divide-Framework --frameworkSmokeTest=Vulkan --smokeOutput=<new empty absolute directory> --smokeRun=<id> --smokeFrames=<presents> --smokeProject=<project> --smokeScene=<scene>` from the repository root.
- [ ] Read diagnostics from `Logs/errors.log` and `Logs/console.log` before concluding a cause.
- [ ] Save each lane's artifact directory to `/tmp/swarm-<pr-id>/worker-<n>/` and return the paths with the report.

## PR-0. Contract, golden corpus, and Boost baseline

**Depends on.** None.

**Files.**

- [ ] Create `docs/decisions/0004-xml-backend.md` with decisions D1 to D4 from Appendix B, marked planned.
- [ ] Edit `docs/architecture/scene-loading.md` to add a planned XML section that names the new document, node handle, and writer.
- [ ] Create `Source/UnitTests/Test-Engine/XMLGoldenFixtures/` with 12 files copied from project-owned XML. Each file covers one shape. The shapes are scene root, node graph, terrain descriptor, material, key bindings, config, a comment-bearing file, an entity-bearing file, and four malformed inputs.
- [ ] Create `Source/UnitTests/Test-Engine/XMLGoldenFixtureTests.cpp`.
- [ ] Keep the Boost probe, the pugixml probe, and the 639-file manifest outside the repository.

**Build.**

- [ ] Write ADR 0004. It records D1 to D4 as defaults, the reason for each, and the alternative it rejects. Status reads planned.
- [ ] Build a scratch Boost probe outside the repo against `boost-property-tree`, installed in a scratch vcpkg. The probe reads with flags `0` and with `trim_whitespace`, then writes. It records how Boost treats the `<?xml ...?>` declaration, comments, whitespace-only text, mixed content, attribute order, escaping of `& < > " '`, `put` output for `F32` and `D64`, and which spellings `get<bool>` accepts.
- [ ] Build a scratch pugixml probe outside the repo against the `pugixml` port. It records which parse flags reproduce each Boost behavior from the list above, and how a custom `xml_writer` reproduces the indent and escaping bytes.
- [ ] Record the trunk read-then-write SHA-256 for every XML file in the repo, 639 entries, in `golden-manifest.txt` outside the repo.
- [ ] Record the trunk baseline for reading and tree build on `Projects/Games/Scenes/WarScene/assets.xml` (292 KB). Use the allocation tracking described in `docs/architecture/memory.md`.
- [ ] Add the Catch2 coverage guard. It enumerates the fixture directory and fails with the name of any required shape that has no fixture.

**You see.**

- [ ] Both probe outputs list the exact bytes each library produces for each behavior above. They are saved as artifacts, not committed.
- [ ] `golden-manifest.txt` has 639 entries, and the count equals the XML file count from a fresh directory walk.

**Verify, unit.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] `XMLGoldenFixtureTests.cpp` passes, and fails with the missing shape's name when a fixture is removed. Run `ctest --preset <test-preset> -R XMLGoldenFixture`.

**Verify, live.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked. Ten lanes on `grok-4.7-xhigh-fast` at the PR head, per the boot recipe.

- [ ] Lane 1. Regression lane against trunk. Re-run the manifest hash pass twice on trunk. Save `lane1-manifest.txt`. Pass when both runs produce 639 identical hashes.
- [ ] Lane 2. Probe the 638 UTF-8 declaration files with both libraries. Save `lane2-decl.txt`. Pass when two probe runs produce the same tree shape for every file.
- [ ] Lane 3. Probe the 34 comment-bearing files with both libraries. Save `lane3-comments.txt`. Pass when every file yields comment nodes in the same places.
- [ ] Lane 4. Probe the entity-bearing file with a read then write in both libraries. Save `lane4-entities.txt`. Pass when each written output equals the input, or the diff is recorded.
- [ ] Lane 5. Probe 10 Games scenes with and without whitespace trimming. Save `lane5-whitespace.txt`. Pass when each difference between the two libraries is recorded.
- [ ] Lane 6. Probe writing ten `F32` and `D64` values, including `0.04`, `1/3`, `1e-7`, and `785.0`. Save `lane6-floats.txt`. Pass when the written text for each is recorded for both libraries.
- [ ] Lane 7. Probe reading `1`, `0`, `true`, `false`, and `TRUE` as bool. Save `lane7-bool.txt`. Pass when the accepted set is recorded for Boost and for the pugixml wrapper.
- [ ] Lane 8. Probe the four malformed fixtures. Save `lane8-errors.txt`. Pass when each gives a parse error in both libraries.
- [ ] Lane 9. Run the existing `XMLParserTests` cases on trunk. Save `lane9-xmlparser.txt`. Pass when every case passes.
- [ ] Lane 10. Smoke baseline. Run the Vulkan smoke on `Projects/Games/Scenes/WarScene` at trunk with 300 presents. Save `lane10-smoke/`. Pass when `events.log` records `RESULT status=success` with at least 300 presents.

**Verify, perf.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] Metric. Parse plus tree build time in milliseconds, and heap allocation count, for `WarScene/assets.xml`.
- [ ] Probe. The trunk-only Boost binary and the pugixml probe, each run 20 times, interleaved.
- [ ] Baseline. Record the Boost median first.
- [ ] Rule. PR-1 must stay within the budget in its perf block, measured against this baseline.

**Review gate.** None. PR-0 is not review-gated.

**Merge.**

- [ ] A clean verdict at the exact head SHA.
- [ ] Bugbot triage done.
- [ ] The root appends PR-0 to the stack for the operator to land.

## PR-1. XML utility on pugixml, with new files only

**Depends on.** PR-0.

**Files.**

- [ ] Edit `vcpkg.json` to add `pugixml`.
- [ ] Edit `Source/CMakeHelpers/ImportPackages.cmake` to add `find_package(pugixml CONFIG REQUIRED)` and link the target the port exports, confirmed in this PR.
- [ ] Create `Source/Utility/Headers/XMLNode.h` with the `XML::Document` owner, the `XML::Node` handle, and the read and write declarations. It includes `pugixml.hpp`.
- [ ] Create `Source/Utility/XMLNode.cpp` with the parse, write, and grammar implementation.
- [ ] Create `Source/UnitTests/Test-Engine/XMLNodeTests.cpp`.

**Build.**

- [ ] `XML::Document` owns a `pugi::xml_document`. Callers hold it through `unique_ptr`, so ownership moves do not depend on the library's move support.
- [ ] `XML::Node` is a non-owning handle over `pugi::xml_node`. It implements the key grammar that ptree used. The grammar has dotted paths and `<xmlattr>` for attributes. In pugixml, attributes are not children, so the wrapper maps `<xmlattr>.name` to `attribute("name")`.
- [ ] Comments and the XML declaration are kept as pugixml node types. Parse flags are set from the PR-0 probe, so comments and declarations survive the round trip where Boost kept them.
- [ ] Whitespace handling follows the PR-0 decision. pugixml drops whitespace-only text unless a whitespace parse flag is set, and that default may not match Boost. The probe settles it.
- [ ] `XML::Write` uses a custom `xml_writer` that reproduces the PR-0 bytes for the two indent settings used today, a tab with one level in `SerializerContext::write` and four spaces in `writeXML`. Escaping follows the PR-0 result.
- [ ] Typed reads return explicit results. Replace each throwing read with `std::optional` or a default-returning `Get<T>`. Do not rely on pugixml's typed getters for bad text. Their fallback rules differ from ptree's, so the wrapper parses and checks.
- [ ] Number parsing uses the helpers in `PlatformDataTypes.h`, not unchecked casts. Boost reads through streams and the global locale. The wrapper must not depend on the locale.
- [ ] Parse errors log once per file through `Console::errorfn` with `ERROR_XML_INVALID_FILE`, the existing localisation key. The error carries the line and column that pugixml reports.
- [ ] Threading. A document is owned by one snapshot. No static scratch storage exists, and the empty-node sentinel is a `const` object.
- [ ] Update `docs/architecture/scene-loading.md` to describe the new types. Mark it planned until PR-2 lands.

**You see.**

- [ ] `XMLNodeTests` passes under `ctest`.
- [ ] The corpus probe reads 639 of 639 files with zero errors.
- [ ] Every fixture where PR-0 showed byte parity writes back to its golden bytes.

**Verify, unit.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] `XMLNodeTests.cpp` covers attributes in order, comment nodes, the declaration, duplicate sibling names, text split by entity references, trim on and off, malformed input with line and column, writer escaping, `Get<T>` with a default on bad text, and `put` through a dotted path that creates intermediate nodes. Run `ctest --preset <test-preset> -R XMLNode`.

**Verify, live.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked. Ten lanes on `grok-4.7-xhigh-fast` at the PR head, per the boot recipe. The probe binary is local and not committed.

- [ ] Lane 1. Regression lane against trunk. Trunk has no `XML::Node`, so record that. Gate the 639 corpus reads and the golden write bytes. Save `lane1-corpus.txt`. Pass when all 639 match the manifest.
- [ ] Lane 2. Read the 535 `Projects/Games` scene XML files. Save `lane2-games.txt`. Pass when zero files error.
- [ ] Lane 3. Read the 68 `Projects/Feature Tests` XML files. Save `lane3-feature.txt`. Pass when zero files error.
- [ ] Lane 4. Read the 19 `Projects/Rendering Experiments` and 6 `Projects/Default` XML files. Save `lane4-rendering.txt`. Pass when zero files error.
- [ ] Lane 5. Read the `assets/` XML, `XML/`, and `ProjectManager/config.xml`. Save `lane5-roots.txt`. Pass when zero files error.
- [ ] Lane 6. Read the 34 comment-bearing files. Save `lane6-comments.txt`. Pass when the comment-node count per file matches PR-0's probe.
- [ ] Lane 7. Read and write the entity-bearing file. Save `lane7-entities.txt`. Pass when bytes match.
- [ ] Lane 8. Read the four malformed fixtures. Save `lane8-errors.txt`. Pass when each logs one error with a line and column.
- [ ] Lane 9. Read and write `WarScene/assets.xml`, the 292 KB largest file. Save `lane9-largest.txt`. Pass when the round trip is byte-identical.
- [ ] Lane 10. Smoke no-regression on `WarScene`. Run the Vulkan smoke with 300 presents. Save `lane10-smoke/`. Pass when `events.log` records `RESULT status=success`.

**Verify, perf.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] Metric. Parse plus tree build time in milliseconds, and heap allocation count, for `WarScene/assets.xml`.
- [ ] Probe. The PR-1 binary and the PR-0 Boost binary, run 20 times each, interleaved.
- [ ] Baseline. The PR-0 Boost median.
- [ ] Rule. The PR-1 median must be at most 1.10 times the Boost median. Its allocation count must not exceed the Boost count from PR-0.

**Review gate.** None. PR-1 is not review-gated.

**Merge.**

- [ ] Run the interrogate skill on D1 and D2 before merge, and record its findings in Appendix B.
- [ ] A clean verdict at the exact head SHA.
- [ ] Bugbot triage done.
- [ ] The root appends PR-1 to the stack.

## PR-2. Type flip from ptree to XML::Node across the engine

**Depends on.** PR-1.

**Files.**

- [ ] Edit every file under `Source/` that names `boost::property_tree` or `ptree`. That is about 54 files, 47 in the engine and 7 tests. Find them with `rg -l "property_tree|ptree" Source`.
- [ ] Edit `Source/Utility/Headers/XMLParser.h` and `Source/Utility/XMLParser.cpp`. Replace `SerializerContext::XmlTree`, `FileSnapshot::_tree`, `readXML`, `writeXML`, `loadDefaultKeyBindings`, and `loadMusicPlaylist`. Delete the `GET_*` and `PUT_*` macros, which have three call sites.
- [ ] Edit `Source/Managers/ProjectManager.cpp` and `Source/ProjectManager/ProjectManager.cpp`. Replace `GetXmlTree`, and replace `boost::algorithm::trim_copy` with `Util::Trim` from `Source/Core/Headers/StringHelper.h`.
- [ ] Edit `Source/Geometry/Importer/MeshImporter.cpp`. Replace the `ptree_error` catch around `import.<xmlattr>.version` with an explicit optional read.
- [ ] Edit `Source/EngineIncludes_pch.h` to remove the `boost/property_tree/ptree.hpp` include. The PCH keeps standard headers only, so XML headers come in where they are used.
- [ ] Serializer headers that take `XML::Node` include `XMLNode.h` directly. This is the main compile-time cost to watch.

**Build.**

- [ ] Run a codemod that renames `boost::property_tree::ptree` and `iptree` to `XML::Node`. The key grammar stays the same, so `.get`, `.put`, `get_child`, and `add_child` keep their names. Keep the codemod outside the repo, and review its full diff in the PR.
- [ ] List every throwing read with `rg 'get<[^>]*>\("[^"]*"\)'` before editing. Convert each to an explicit result. Exceptions do not carry data errors.
- [ ] Replace the static `g_emptyPtree` singletons in `XMLParser.cpp`, `SceneGraph.cpp`, `Material.cpp`, and `SceneGraphNode.cpp` with the `const` empty-node sentinel.
- [ ] Keep the `SaveSnapshot` ordering in `Scene::saveXML` and `SceneGraph::saveToXML` unchanged, because `writeSnapshot` runs on another thread.
- [ ] Build warning-free on Windows, Linux, and macOS, for x64 and arm64 where CI covers them, per `AGENTS.md`.

**You see.**

- [ ] `rg "property_tree|ptree" Source` returns zero matches.
- [ ] Every one of the 639 files round-trips to its PR-0 golden hash.

**Verify, unit.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] The existing `XMLParserTests`, `WaterTests`, `TerrainTests`, `PhysicsTests`, `NodeEditorTests`, `NavigationSetupTests`, and `MaterialReadinessTests` pass on `XML::Node`. Run `ctest --preset <test-preset>`.
- [ ] A coverage guard lists every `saveToXML` and `loadFromXML` pair from the 47 engine files and fails, naming each pair without a round-trip test.

**Verify, live.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked. Ten lanes on `grok-4.7-xhigh-fast` at the PR head, per the boot recipe.

- [ ] Lane 1. Regression lane against trunk. Round-trip all 639 files at trunk and at head and compare bytes. Save `lane1-roundtrip.txt`. Pass when head equals trunk for every file.
- [ ] Lane 2. Load a stratified sample of 20 `Projects/Games` scenes through the smoke harness with `--smokeFrames=30`. Save `lane2-games/`. Pass when each run records `RESULT status=success`.
- [ ] Lane 3. Load five `Projects/Feature Tests` scenes, including `TestNavigation`, the same way. Save `lane3-feature/`. Pass when each run records success.
- [ ] Lane 4. Load `Projects/Rendering Experiments/Scenes/TestPBR` and `TestReflections`. Save `lane4-rendering/`. Pass when each run records success.
- [ ] Lane 5. Vulkan smoke on `WarScene` with 300 presents. Save `lane5-warscene/`. Pass when `events.log` records success and no validation message appears.
- [ ] Lane 6. Save `WarScene` from the editor through `control-cli`, and diff the saved files against trunk's save from the same camera. Save `lane6-save/`. Pass when the diff is empty.
- [ ] Lane 7. Edit `assetLoaderThreads` in `XML/config.xml`, reload, and read the applied value from `Logs/console.log`. Save `lane7-config.txt`. Pass when the value applies.
- [ ] Lane 8. Load `XML/keyBindings.xml` and compare the mapping counts in the log with trunk. Save `lane8-keys.txt`. Pass when the counts match.
- [ ] Lane 9. Load a truncated scene XML. Save `lane9-truncated/`. Pass when the error is logged once and the engine does not crash.
- [ ] Lane 10. Screenshot a terrain and water scene at trunk and at head. Mask the animated water and the clock. Save `lane10-terrain.png` for each. Pass when the masked mean pixel difference is at most 0.5 percent.

**Verify, perf.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] Metric. Scene load time in milliseconds for `WarScene`, and its peak heap, measured by the smoke output.
- [ ] Probe. The smoke run at trunk and at head, 10 runs each, interleaved.
- [ ] Baseline. Record the trunk median first.
- [ ] Rule. The head median load time must be at most 1.05 times the trunk median. The head peak heap must be at most 1.10 times the trunk peak. These budgets are proposals. The operator may change them.

**Review gate.** None. PR-2 is not review-gated. The editor's save path keeps its interface.

**Merge.**

- [ ] A separate reviewer agent reviews the codemod diff and the hand edits.
- [ ] A clean verdict at the exact head SHA.
- [ ] Bugbot triage done.
- [ ] The root appends PR-2 to the stack. The operator lands it.

## PR-3. Remove boost-property-tree from the manifest

**Depends on.** PR-2.

**Files.**

- [ ] Edit `vcpkg.json` to remove `boost-property-tree`.
- [ ] Edit `docs/architecture/scene-loading.md` to mark the XML section implemented.
- [ ] Edit `docs/decisions/0004-xml-backend.md` to mark the status implemented.
- [ ] Edit `docs/architecture/audio.md` only if it names property_tree.

**Build.**

- [ ] Run `vcpkg depend-info` on the manifest before and after the change. Record which Boost ports leave the dependency closure. The removed port declares 15 Boost dependencies, so the shrink should be large.
- [ ] Keep `boost-asio` and its dependencies, including `boost-headers` and `boost-system`. The networking code still uses them.
- [ ] Keep `expat::expat` in `EXTERNAL_LIBS` in `Source/CMakeHelpers/ImportPackages.cmake`. CEGUI is configured with `ExpatParser` in `Source/ThirdParty/CMakeHelpers/ImportLargeLibs.cmake`, so the engine still needs the link for it.

**You see.**

- [ ] A clean manifest install and configure on Windows, Linux, and macOS with zero warnings.
- [ ] The Boost port list from `vcpkg depend-info` shrinks by the ports recorded in the build box.

**Verify, unit.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] The full `Test-Engine` suite passes. Run `ctest --preset <test-preset>`.

**Verify, live.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked. Ten lanes on `grok-4.7-xhigh-fast` at the PR head, per the boot recipe.

- [ ] Lane 1. Regression lane against trunk. Round-trip the 639 files and compare with trunk's bytes. Save `lane1-roundtrip.txt`. Pass when head equals trunk.
- [ ] Lane 2. Windows Debug smoke on `WarScene` with 300 presents. Save `lane2-win-debug/`. Pass when success is recorded.
- [ ] Lane 3. Windows Release smoke on `WarScene` with 300 presents. Save `lane3-win-release/`. Pass when success is recorded.
- [ ] Lane 4. Linux smoke on `WarScene` with 300 presents. Save `lane4-linux/`. Pass when success is recorded.
- [ ] Lane 5. macOS smoke on `WarScene` with 300 presents. Save `lane5-macos/`. Pass when success is recorded.
- [ ] Lane 6. Vulkan validation check. Scan the events log of lane 2 for validation messages. Save `lane6-validation.txt`. Pass when none appear.
- [ ] Lane 7. OpenGL smoke on `Projects/Feature Tests/Scenes/TestNavigation`. Save `lane7-opengl/`. Pass when success is recorded.
- [ ] Lane 8. Load `Projects/Default` and check the console for load errors. Save `lane8-default.txt`. Pass when zero errors are logged.
- [ ] Lane 9. Launch the project manager and confirm it lists the projects. Save `lane9-projects.png`. Pass when every project appears.
- [ ] Lane 10. Open `WarScene` in the editor and reload it. Save `lane10-editor.png`. Pass when it reloads without errors.

**Verify, perf.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] Metric. Time to first present for `WarScene`, and the installed size of the vcpkg tree.
- [ ] Probe. The smoke run at trunk and at head, 10 runs each, interleaved, and the installed size with and without the change.
- [ ] Baseline. Record the trunk median and size first.
- [ ] Rule. Head first-present time must be at most 1.05 times trunk. The installed size must not grow.

**Review gate.** None. PR-3 is not review-gated.

**Merge.**

- [ ] A clean verdict at the exact head SHA.
- [ ] Bugbot triage done.
- [ ] The root appends PR-3 to the stack. The operator lands it.

## Close the program

- [ ] Every box above is checked with its evidence.
- [ ] Reply to the operator with the report the execution playbook names.

## Appendix A. Prototype evidence

What was checked this session, from the repository and the vcpkg tree.

- **Ptree surface.** About 194 matching lines across 54 files under `Source/`. Seven of the files are tests. The grammar uses `<xmlattr>` for attributes, `<xmlcomment>` for comments, dotted paths, and repeated `node` children in `SceneGraph::saveToXML`.
- **Corpus.** 639 XML files outside `vcpkg`, `build`, `Cache`, and `Logs`. 535 are under `Projects/Games`, 68 under `Projects/Feature Tests`, 19 under `Projects/Rendering Experiments`, and 6 under `Projects/Default`. The rest are under `assets/`, `XML/`, and `ProjectManager/`.
- **Corpus features.** All 638 declarations say UTF-8. 34 files contain comments. One file contains entity references. None has CDATA or a DOCTYPE. The largest file is `Projects/Games/Scenes/WarScene/assets.xml` at 292 KB.
- **Expat.** `expat` is in `vcpkg.json`. `Source/CMakeHelpers/ImportPackages.cmake` calls `find_package(expat CONFIG REQUIRED)` and links `expat::expat` into `EXTERNAL_LIBS`. No C++ file in `Source/` includes `expat.h` or calls an `XML_` function. Expat is a streaming parser only. It builds no tree and writes no XML, so as a read and write backend it would need a hand-written tree and writer.
- **CEGUI.** `Source/ThirdParty/CMakeHelpers/ImportLargeLibs.cmake` configures CEGUI with `CEGUI_XML_PARSER ExpatParser`. The CEGUI source is fetched at configure time and is not present locally. Its use of expat is inferred from that setting, not read.
- **Candidates in the vcpkg tree.** `pugixml` 1.16, MIT, with no runtime dependencies, in `vcpkg/ports/pugixml` and in the baseline. `tinyxml2` 11.0.0, Zlib, with no runtime dependencies, in `vcpkg/ports/tinyxml2` and in the baseline. `rapidxml` 1.13 is in the ports tree but is a parser with no maintained writer of its own, so it is not considered further. The `boost-property-tree` port declares 15 Boost dependencies.

Unproven, and settled by PR-0 and PR-1.

- The exact bytes Boost writes for declarations, comments, indentation, escapes, and numbers.
- Whether pugixml's parse flags reproduce Boost's whitespace and trim behavior.
- Which spellings Boost's `get<bool>` accepts, and what the wrapper must match.
- Whether a custom `xml_writer` reproduces the tab and four-space indent bytes exactly.
- Parse time and heap use for pugixml against ptree. These are guesses until PR-0 and PR-1 measure them.
- Whether `vcpkg depend-info` drops `boost-serialization` and `boost-multi-index`. This is a guess until PR-3 runs the check.

No build ran. Boost and pugixml are not installed on this machine, so neither probe has run.

## Appendix B. Alternatives rejected, and decisions taken by default

Decisions the operator can change. Each has a default applied now, so the plan can proceed.

- **D1. Backend.** Default is pugixml, with a thin engine wrapper for the key grammar. Expat is rejected as the read and write backend because it is parse-only. Using it would mean building a tree and a writer ourselves. Expat stays linked for CEGUI. tinyxml2 is the alternative. It also has no runtime dependencies. Its printer uses fixed indentation options, so matching the tab and four-space bytes would need more custom code. pugixml's writer takes a custom `xml_writer`, so the byte parity work stays in one place. PR-1 can switch to tinyxml2 if pugixml fails the writer parity check.
- **D2. API shape.** Default keeps the ptree key grammar, dotted paths, `<xmlattr>`, and `<xmlcomment>`, over pugixml nodes. It changes throwing reads to explicit results. This keeps the call sites in about 47 files almost unchanged. Alternative is typed node handles, which adds churn now for a cleaner surface later.
- **D3. Output.** Default is byte parity with Boost for every unedited file. Alternative is accepting a one-time reformat of all 639 files. That would turn each scene's first save into a whole-file diff, so it is rejected for now.
- **D4. Numbers.** Default keeps the digits Boost writes today. Changing precision to round-trip is a separate decision, because it changes saved values.

Rejected alternatives.

- **Expat as the backend.** It is parse-only, so it needs our own tree and writer. Expat stays linked for CEGUI.
- **Keep ptree and swap only the parser.** The tree type is most of the cost, so a parser swap leaves the work undone.
- **A ptree to `XML::Node` adapter during migration.** Rejected by the migrate-callers-then-delete-legacy-apis principle. The adapter would be throwaway state.
- **Typed schema code generation.** Rejected. The data is hand-authored and key-driven, and there is no schema file to derive from.

## Appendix C. Risks

- **Byte parity.** A writer difference rewrites many scene files. PR-0 pins the bytes, and PR-1 and PR-2 check against them.
- **Whitespace and trim.** The two existing read paths differ. `SerializerContext::read` trims and `loadDefaultKeyBindings` does not. pugixml drops whitespace-only text by default. PR-0 probes both modes, and PR-1 keeps both.
- **Locale.** Boost reads and writes numbers through streams and the global locale. The wrapper must match the current output without depending on the locale, and PR-0 records that output.
- **Compile time.** Serializer headers now include pugixml. PR-2 keeps the include out of the PCH and out of broadly included headers, and it measures the compile-time change.
- **Throwing reads.** `MeshImporter` relies on `ptree_error` for a missing version. PR-2 converts the call sites by hand, and the coverage guard catches a missed one.
- **Thread safety.** `writeSnapshot` runs off-thread. Each snapshot owns its document through `unique_ptr`, and PR-2 keeps the snapshot order.
- **Large flip.** PR-2 touches about 50 files at once. The codemod and the golden hashes keep it reviewable. A separate reviewer agent checks the diff.
- **Transitive Boost removal.** `boost-asio` still needs `boost-headers` and `boost-system`, so the Boost tree shrinks but does not disappear. PR-3 records the result.
- **CEGUI.** CEGUI uses expat through its own parser, so `expat::expat` stays linked.
- **Observed, out of scope.** `PopulatePressRelease` in `Source/Utility/XMLParser.cpp` uses static scratch vectors. It is safe only while key binding loads stay on one thread. PR-1 must not make the loads concurrent.

## Appendix D. Links and reading list

Read before editing:

- `AGENTS.md`, for coding standards, the smoke harness, and the tests rules.
- `docs/architecture/scene-loading.md`, for the XML and frame phase contracts.
- `docs/architecture/memory.md`, for allocation tracking used in the perf boxes.
- `docs/decisions/README.md`, for the ADR format.
- `Source/Utility/Headers/XMLParser.h` and `Source/Utility/XMLParser.cpp`, the current XML layer.
- `Source/UnitTests/Test-Engine/XMLParserTests.cpp`, the existing behavior contract.
- `vcpkg/ports/pugixml` and `vcpkg/ports/tinyxml2`, for the candidate ports.

Skills and routing:

- PR-1 gets the **interrogate** skill on D1 and D2, because the backend choice is contested.
- PR-2 gets the **how** skill on the save path, `Scene::saveXML` through `SceneGraph::saveToXML`, before the codemod runs.
- The run trail follows the **show-me-your-work** skill, kept local unless the operator asks for an auditable record.

Principles that shaped this plan:

- **Migrate callers then delete legacy APIs.** Drove the single type flip in PR-2 and rejected the adapter.
- **Sequence verifiable units.** Drove the four PRs, each ending in a check.
- **Model the domain.** The data is an ordered tree of named nodes with attributes and duplicate names allowed. Each file is one owned document.
- **Type system discipline.** Drove explicit results in place of throwing reads, and kept the library's types out of the PCH.
- **Laziness protocol.** Drove choosing a library with no runtime dependencies, and keeping the ptree key grammar so call sites change type names and not structure.
- **Boundary discipline.** Parse once at the file boundary, then trust the typed tree inside serializers.
- **Prove it works.** Drove the golden hashes, the probes, and the smoke lanes over reading the code alone.
