<!-- Copyright (c) 2026 DIVIDE-Studio -->

# XML property_tree removal plan

Replace `boost::property_tree` with pugixml, a read and write XML library in the vcpkg tree with no runtime dependencies, then remove `boost-property-tree` from `vcpkg.json`. Expat is parse-only, so it cannot be the read and write backend alone. The decisions are recorded in [ADR 0004](../decisions/0004-xml-backend.md). Saved files keep their data, not their bytes: one commit re-saves the repo's XML through the new writer, and semantic round-trip tests guard the data after that. Maintainers get one XML module in `Source/Utility` with a typed API and no Boost dependency. Four PRs run in order: PR-0 contract and golden fixtures, PR-1 XML utility, PR-2 caller migration, and PR-3 Boost removal.

The gain is load-time speed, less memory churn while loading, and a lighter dependency tree. Frame time does not change, because XML is read and written only while loading and saving.

## How to read this

One box is one unit of work. Every box names the evidence that checks it. A nested box is a sub-step of the box above it. Check a box only when its evidence exists: a file, a log line, a test run, or a SHA.

## Program rules

- [ ] Follow the agent workflow in `AGENTS.md`. Each PR gets a quick smoke on `Projects/Games/Scenes/WarScene` with `Tools/FrameworkSmokeTest.ps1 -DiagnosticPresents` before it opens, and a review by a separate agent with fresh context before it merges.
- [ ] Each PR stacks on the one before it and targets that branch. After the parent merges, retarget the child to `master`.
- [ ] Hold the file boundaries. PR-0 touches only docs, the fixture directory, and its test. PR-1 touches the new XML files, their tests, the allocation origin enum and its smoke report keys, the PCH, `vcpkg.json`, `Source/CMakeHelpers/ImportPackages.cmake`, and docs. PR-2 touches the engine and test files named in its section, and the repo XML in its re-save commit. PR-3 touches `vcpkg.json`, the migration helper, and docs.
- [ ] Sequencing. PR-2 edits serializers in terrain, vegetation, particles, and physics, which PRs #106, #111, and #119 also edit. PR-2 starts only after those three merge. PR-1 adds new files only and does not wait for them.
- [ ] Builds are warning-free and tests pass on every platform CI covers, per `AGENTS.md`.

## PR-0. Contract and golden fixtures

**Depends on.** None. Branch `dvd/xml-pr0`, from `origin/master`.

**Files.**

- [x] Create `docs/decisions/0004-xml-backend.md`, marked planned. Evidence: `761061c8b`.
- [x] Edit `docs/architecture/scene-loading.md` to add a planned XML section. Evidence: `761061c8b`.
- [x] Create `Source/UnitTests/Test-Engine/XMLGoldenFixtures/` with 12 files copied from project-owned XML. The shapes are scene root, node graph, terrain descriptor, material, key bindings, config, a comment-bearing file, an entity-bearing file, and four malformed inputs. Evidence: `761061c8b`.
- [x] Create `Source/UnitTests/Test-Engine/XMLGoldenFixtureTests.cpp` and register it in `TEST_ENGINE_SOURCE`. Evidence: `606dc09e4`. (It was later removed; `XMLNodeTests.cpp` loads the same fixtures for its parse-failure and round-trip cases.)

**Verify, unit.**

- [x] `Divide-Test-Engine "[xml][golden]"` passes: valid fixtures populate a tree without throwing, malformed fixtures do not throw, and the entity fixture decodes `&amp;`, `&lt;`, `&quot;`, `&apos;`, and `&#65;`. A missing fixture fails with its shape name. Evidence: 2 test cases, 37 assertions, at `606dc09e4`.

**Verify, live.**

- [ ] Quick smoke on `WarScene` with `-DiagnosticPresents`. Pass when `events.log` records `RESULT status=success`.

**Merge.**

- [ ] Review by a separate agent.

## PR-1. XML utility on pugixml, with new files only

**Depends on.** PR-0 merged. Branch `dvd/xml-pr1`, from `origin/master`.

**Files.**

- [x] Edit `vcpkg.json` to add `pugixml`.
- [x] Edit `Source/CMakeHelpers/ImportPackages.cmake` to add `find_package(pugixml CONFIG REQUIRED)` and link `pugixml::pugixml`, the target the port exports.
- [x] Create `Source/Utility/Headers/XMLNode.h` with `XML::Document`, `XML::Node`, `XML::ParseValue`, and `XML::FormatValue`. It forward-declares pugixml's types, so `pugixml.hpp` stays in `XMLNode.cpp`.
- [x] Create `Source/Utility/XMLNode.cpp` with the parse, write, lookup, and allocation implementation.
- [x] Edit `Source/Core/Memory/Headers/AllocationTracker.h` to add `ExternalAllocationOrigin::PUGIXML`. Report it as `ext_pugixml_count` and `ext_pugixml_bytes` from `Source/Core/RenderSmokeTest.cpp`, require both keys in `Tools/FrameworkSmokeTest.ps1`, and list it in `docs/architecture/memory.md`.
- [x] Add `<cstdlib>` and `<cerrno>` to `Source/EngineIncludes_pch.h`.
- [x] Create `Source/UnitTests/Test-Engine/XMLNodeTests.cpp` and register it in `TEST_ENGINE_SOURCE`.

**Baseline, before any code.** Measured on trunk with a Release probe outside the repository, built against the vcpkg Boost headers and pugixml 1.16.

- [x] Parse plus tree build for `Projects/Games/Scenes/WarScene/assets.xml` (292 KB), 20 runs. Boost `read_xml` into `iptree` with `trim_whitespace`: median 8.84 ms, 109,867 allocations, 11.07 MB requested. pugixml with the PR-1 parse flags: median 0.59 ms, 15 allocations, 0.76 MB requested.
- [x] Boost `get<bool>` accepts `1`, `0`, `true`, and `false` with surrounding whitespace, and rejects `TRUE`, `True`, `yes`, `2`, `-1`, and empty text. `put<bool>` writes `true` and `false`.
- [x] Boost writes `F32` with 9 and `D64` with 17 significant digits in `%g` form: `0.04f` is `0.0399999991`, `1.f/3.f` is `0.333333343`, `1e-7f` is `1.00000001e-07`, `785.f` is `785`, and `0.04` is `0.040000000000000001`.
- [x] Boost reads integers and floats with surrounding whitespace and a leading `+`, and floats as `.5`, `5.`, and `1e3`. It rejects `inf`, `nan`, and `1,5`. MSVC's stream also accepts `0x10` as a float and reads `-1` as `4294967295` for an unsigned type; the wrapper rejects both.
- [x] Boost's `trim_whitespace` trims text, collapses each inner whitespace run to one space, and empties whitespace-only text. Without it, text is kept as written. Attributes are never changed in either mode. Mixed content is concatenated, which no repo file relies on.

**Build.**

- [x] `XML::Document` owns its `pugi::xml_document` through `unique_ptr`, so moving a document keeps its nodes valid. It holds a lookup mode, case-sensitive by default or case-insensitive (ADR D5).
- [x] `XML::Node` is a non-owning handle over a pugixml node with a native API: child by name, iteration over same-named children, attribute by name, typed value reads with a fallback, and typed reads that return `std::optional`. Names, text, and attributes come back as `std::string_view`. Lookups use the owning document's mode. No dotted paths, no `<xmlattr>` or `<xmlcomment>` keys, and no throws (ADR D2). An invalid `Node{}` takes the place of the empty-ptree singletons.
- [x] Typed reads use `std::from_chars` and writes use `std::to_chars`, so neither depends on the locale. Where the standard library lacks floating-point `<charconv>`, as some libc++ versions do, floats go through `strtof`/`strtod` and `snprintf` under a fixed `"C"` locale set with `uselocale`. pugixml's typed getters are not used, because their fallback rules differ from ptree's.
- [x] Writes keep the number digits recorded in the baseline (ADR D4). Indentation and empty-element form follow pugixml's writer.
- [x] A read parses into a temporary document and swaps it in only on success. On failure the document is unchanged, and `Console::errorfn` logs `ERROR_XML_INVALID_FILE` once with the line and column computed from pugixml's offset (ADR D6).
- [x] `XML::Whitespace::TRIM` reproduces `trim_whitespace`: pugixml's `parse_trim_pcdata`, then one pass that collapses inner whitespace runs. `XML::Whitespace::KEEP` uses `parse_ws_pcdata_single`. Neither mode sets `parse_wconv_attribute`, so attribute values keep tabs and line breaks as Boost does. Case-insensitive lookups fold ASCII only.
- [x] `XML::InstallAllocator` installs allocation functions with `pugi::set_memory_management_functions`. `PlatformInit` and the unit test `main` call it before any thread starts, because the functions are global and the vcpkg assimp port links the same pugixml. They use `mi_malloc`/`mi_free` when mimalloc is enabled, `std::malloc`/`std::free` otherwise, and record each request with `Memory::RecordExternalRequest` (ADR D7).
- [x] Threading. A document is owned by one caller. No static scratch storage exists.
- [x] Update `docs/architecture/scene-loading.md` to describe the new types.

**Verify, unit.**

- [x] `XMLNodeTests.cpp` covers attributes in order, comment nodes, the declaration, same-named siblings, text split by entity references, trim on and off, typed reads with a default and with an optional on bad text, and writer escaping.
- [x] A case-insensitive document finds `assetLoaderThreads` when asked for `AssetLoaderThreads`, and a case-sensitive document does not.
- [x] A malformed fixture read into a populated document leaves it unchanged and logs one error with a line and column.
- [x] Each golden fixture round-trips semantically: load, save, load again, and save again gives the same element names, attributes, comments, and text, and the two saved outputs are identical.
- [x] Reading a fixture records requests under the pugixml allocation origin.

**Verify, live.**

- [x] The hidden `[xml_corpus]` test in `XMLNodeTests.cpp` reads every repo XML file through `XML::Document`. It reads 650 files: 179 load and 471 fail, because Boost wrote names that are not valid XML and pugixml rejects them. PR-2 owns the fix; see "Legacy names" there. The test stays hidden until PR-2 makes it pass. (It was later removed; see "Verify, unit" under PR-2.)
  - 464 files have element names that start with a digit, such as `<RenderStates><0>` in scene node files.
  - 3 files have attribute names that start with a digit, such as `<WorldMat 00="1" ...>`.
  - 8 files have parentheses in element names, such as `<Cloud__layer__height__range__(m)>` in sky nodes.
- [ ] Quick smoke on `WarScene` with `-DiagnosticPresents`.

**Verify, perf.**

- [ ] Rerun the baseline measurement on `XML::Document`, 20 runs interleaved with the trunk binary. The median time must be at most the trunk median, and the allocation count must not exceed it.

**Merge.**

- [ ] Review by a separate agent.

## PR-2. Migrate callers from ptree to XML::Node

**Depends on.** PR-1, and PRs #106, #111, and #119 merged.

**Files.**

- [ ] Edit every file under `Source/` that names `boost::property_tree` or `ptree`. That is about 54 files, 47 in the engine and 7 tests. Find them with `rg -l "property_tree|ptree" Source`.
- [ ] Edit `Source/Utility/Headers/XMLParser.h` and `Source/Utility/XMLParser.cpp`. Replace `SerializerContext::XmlTree`, `FileSnapshot::_tree`, `readXML`, `writeXML`, `loadDefaultKeyBindings`, and `loadMusicPlaylist`. Keep the `GET_PARAM`, `GET_PARAM_ATTRIB`, `PUT_PARAM`, and `PUT_PARAM_ATTRIB` macros, which have about 340 call sites in `Source/Core/Configuration.cpp`, on a member-path walker over `XML::Node` (ADR D2). Delete the `TEMP` variants.
- [ ] Edit `Source/Managers/ProjectManager.cpp` and `Source/ProjectManager/ProjectManager.cpp`. Replace `GetXmlTree` with a case-insensitive document, and replace `boost::algorithm::trim_copy` with `Util::Trim` from `Source/Core/Headers/StringHelper.h`.
- [ ] Edit `Source/Geometry/Importer/MeshImporter.cpp`. Replace the `ptree_error` catch around `import.<xmlattr>.version` with an optional attribute read.
- [ ] Edit `Source/EngineIncludes_pch.h` to remove the `boost/property_tree/ptree.hpp` include. XML headers come in where they are used.

**Build.**

- [ ] Convert each serializer from ptree key strings to `XML::Node` calls. Engine code gets no general dotted-path helper; the configuration member-path walker and the unit-test fixture helpers are the exceptions recorded in ADR D2.
- [ ] List every throwing read with `rg 'get<[^>]*>\("[^"]*"\)'` before editing. Convert each to a read with a default or an optional. Exceptions do not carry data errors.
- [ ] Replace the static `g_emptyPtree` singletons in `XMLParser.cpp`, `SceneGraph.cpp`, `Material.cpp`, and `SceneGraphNode.cpp` with a default-constructed `XML::Node{}`, which reads as missing.
- [ ] Keep the `SaveSnapshot` ordering in `Scene::saveXML` and `SceneGraph::saveToXML` unchanged, because `writeSnapshot` runs on another thread.
- [ ] Legacy names. Every element and attribute name the engine writes is valid XML. Compatibility with Boost-written files is not required (ADR D8), so the engine ships no converter for files outside the repo.
  - `Material` render states: each per-pass entry is a `<State index="N">` child of `<RenderStates>`, in place of an element named `N`.
  - `Material` samplers: each entry is a `<Sampler index="N">` child of `<SamplerDescriptors>`, in place of an element named `N` that wrapped a `<Sampler>` element.
  - `EditorComponent` matrix fields: the attributes are `m00` through `m33`, in place of `00` through `33`.
  - `Util::MakeXMLSafe` in `Source/Core/Headers/StringHelper.inl` also replaces `(` and `)` with `__`, and prefixes `_` to a name that starts with a digit.
  - Convert the repo files that hold the old names in the same commit as the writer changes. The conversion is a one-off script run outside the engine, not engine code, and is not committed.
- [ ] Last commit of the PR, on its own: re-save every repo XML file through the new writer. The commit changes formatting only. A semantic diff of each file against the legacy-names commit, comparing element names, attributes, comments, and text, is empty.

**You see.**

- [ ] `rg "property_tree|ptree" Source` returns no matches.

**Verify, unit.**

- [ ] The hidden `[xml_corpus]` test passes, and loses its hidden tag. Superseded: the corpus test scanned repository content, so it was removed under the unit test scope in `AGENTS.md`; the golden fixtures and the serializer coverage guard cover the XML layer.
- [ ] The existing `XMLParserTests`, `WaterTests`, `TerrainTests`, `PhysicsTests`, `NodeEditorTests`, `NavigationSetupTests`, and `MaterialReadinessTests` pass on `XML::Node`.
- [ ] A coverage guard, `Every XML serializer has round-trip coverage` in `Source/UnitTests/Test-Engine/XMLSerializerTests.cpp`, finds every save and load function for XML in the engine and fails, naming each one that is not listed. Each is listed with the round-trip test that covers it; load paths that need a GPU or a live scene graph name the smoke scene that loads them; scene and node saves, which run only from the editor, are listed for the editor save check under "Verify, live".
- [ ] A config test reads `XML/config.xml` with keys in a different case and gets the same values as trunk.

**Verify, live.**

- [ ] Smoke `WarScene` with 300 presents. Pass when `events.log` records `RESULT status=success` with no validation message.
- [ ] Smoke `Projects/Feature Tests/Scenes/TestNavigation`, `Projects/Rendering Experiments/Scenes/TestPBR`, and `Projects/Rendering Experiments/Scenes/TestReflections` with `-DiagnosticPresents`.
- [ ] Save `WarScene` from the editor after the re-save commit, and check that the saved files have no diff.
- [ ] Load a truncated scene XML. Pass when the error is logged once and the engine keeps running.

**Verify, perf.**

- [ ] Scene load time and peak heap for `WarScene` from the smoke output, 10 runs at trunk and 10 at head, interleaved. Head median load time is at most the trunk median, and head peak heap is at most the trunk peak. These budgets are proposals that the user may change.

**Merge.**

- [ ] Review by a separate agent, covering the hand edits and the re-save commit separately.

## PR-3. Remove boost-property-tree and the migration helper

**Depends on.** PR-2.

**Files.**

- [ ] Edit `vcpkg.json` to remove `boost-property-tree`.
- [x] PR-2 added no migration-only dotted-path helper, so PR-3 has none to delete.
- [ ] Edit `docs/architecture/scene-loading.md` to mark the XML section implemented.
- [ ] Edit `docs/decisions/0004-xml-backend.md` to mark the status implemented.

**Build.**

- [ ] Run `vcpkg depend-info` on the manifest before and after the change, and record which Boost ports leave the dependency closure.
- [ ] Keep `boost-asio` and its dependencies, including `boost-headers` and `boost-system`. The networking code still uses them.
- [ ] Keep `expat::expat` in `EXTERNAL_LIBS` in `Source/CMakeHelpers/ImportPackages.cmake`. CEGUI is configured with `ExpatParser` in `Source/ThirdParty/CMakeHelpers/ImportLargeLibs.cmake`.

**You see.**

- [ ] `rg "property_tree|ptree" Source` returns zero matches.
- [ ] A clean manifest install and configure on Windows, Linux, and macOS with zero warnings.

**Verify, unit.**

- [ ] The full `Divide-Test-Engine` suite passes.

**Verify, live.**

- [ ] Smoke `WarScene` with 300 presents in Debug and in Release on Windows, and with the engine's smoke mode on Linux and macOS.
- [ ] Launch the project manager and confirm it lists every project.

**Merge.**

- [ ] Review by a separate agent.

## Appendix A. Evidence

What was checked, from the repository and the vcpkg tree.

- **Ptree surface.** About 194 matching lines across 54 files under `Source/`. Seven of the files are tests. Callers use `<xmlattr>` for attributes, `<xmlcomment>` for comments, dotted paths, and repeated `node` children in `SceneGraph::saveToXML`.
- **Case-insensitive callers.** `SerializerContext::XmlTree` in `Source/Utility/Headers/XMLParser.h` and `GetXmlTree` in `Source/ProjectManager/ProjectManager.cpp` use `boost::property_tree::iptree`.
- **Corpus.** 639 XML files outside `vcpkg`, `build`, `Cache`, and `Logs`. 535 are under `Projects/Games`, 68 under `Projects/Feature Tests`, 19 under `Projects/Rendering Experiments`, and 6 under `Projects/Default`. The rest are under `assets/`, `XML/`, and `ProjectManager/`.
- **Corpus features.** All 638 declarations say UTF-8. 34 files contain comments. One file contains entity references. None has CDATA or a DOCTYPE. The largest file is `Projects/Games/Scenes/WarScene/assets.xml` at 292 KB.
- **Expat.** `expat` is in `vcpkg.json`. `Source/CMakeHelpers/ImportPackages.cmake` calls `find_package(expat CONFIG REQUIRED)` and links `expat::expat` into `EXTERNAL_LIBS`. No C++ file in `Source/` includes `expat.h` or calls an `XML_` function. Expat builds no tree and writes no XML.
- **CEGUI.** `Source/ThirdParty/CMakeHelpers/ImportLargeLibs.cmake` configures CEGUI with `CEGUI_XML_PARSER ExpatParser`. The CEGUI source is fetched at configure time. Its use of expat is inferred from that setting.
- **Candidates in the vcpkg tree.** `pugixml` 1.16, MIT, with no runtime dependencies. `tinyxml2` 11.0.0, Zlib, with no runtime dependencies. `rapidxml` 1.13 has no maintained writer. The `boost-property-tree` port declares 15 Boost dependencies.
- **Allocation seams.** `Memory::RecordExternalRequest` and `ExternalAllocationOrigin` in `Source/Core/Memory/Headers/AllocationTracker.h` already record external libraries such as Jolt and Detour.
- **Trunk error behaviour.** PR-0 showed that trunk `readXML` can leave a partly filled tree on a mismatched-tag fixture, and that tests reaching its error path need `platformInitRunListener::LocalizationScope`.

PR-1 measured Boost's value rules and parse cost; the results are in its **Baseline** block.

Not yet measured:

- Whether `vcpkg depend-info` drops `boost-serialization` and `boost-multi-index`. PR-3 runs the check.

## Appendix B. Alternatives rejected

- **Expat as the backend.** It is parse-only, so it needs a hand-written tree and writer. Expat stays linked for CEGUI.
- **tinyxml2.** It also has no runtime dependencies, but it has no documented hook for replacing its allocator, which ADR D7 needs. pugixml provides `pugi::set_memory_management_functions`.
- **Keep ptree and swap only the parser.** The tree type is most of the cost, so a parser swap leaves the work undone.
- **Keep the ptree key grammar inside `XML::Node`.** It would keep runtime path parsing and ptree's key quirks, and lose most of pugixml's benefit. A dotted-path helper is allowed only as a migration aid, deleted in PR-3.
- **Byte parity with Boost's writer.** Indentation, empty-element form, and float formatting differ between the writers. Matching them byte for byte needs a custom writer that only preserves formatting. One re-save commit is cheaper and keeps later diffs clean.
- **A long-lived ptree to `XML::Node` adapter.** Two ways to address the same data would remain, and every new caller would have to pick one.
- **Typed schema code generation.** The data is hand-authored and key-driven, and there is no schema file to derive from.

## Appendix C. Risks

- **Whitespace and trim.** The two existing read paths differ. `SerializerContext::read` trims and `loadDefaultKeyBindings` does not. pugixml drops whitespace-only text by default. PR-1 keeps both modes and tests them.
- **Case.** Config and project manager lookups ignore case today. A lookup that becomes case-sensitive silently falls back to defaults. PR-1 and PR-2 test the case-insensitive mode.
- **Locale.** Boost reads and writes numbers through streams and the global locale. The wrapper must match the recorded digits without depending on the locale.
- **Compile time.** Serializer headers forward-declare `XML::Node`, and `XMLNode.h` forward-declares the pugixml types, so only `XMLNode.cpp` includes pugixml. The include stays out of the PCH and out of broadly included headers.
- **Throwing reads.** `MeshImporter` relies on `ptree_error` for a missing version. PR-2 converts the call sites by hand, and the coverage guard catches a missed pair.
- **Thread safety.** `writeSnapshot` runs off-thread. Each snapshot owns its document through `unique_ptr`, and PR-2 keeps the snapshot order. The pugixml allocation functions are global and must be installed once, before any XML is read. `PlatformInit` does this. The project manager executable does not call `PlatformInit`, so PR-2 calls `XML::InstallAllocator` from its `main`.
- **Large migration.** PR-2 touches about 50 files. The re-save commit stays separate so reviewers can read the code changes without formatting noise.
- **Merge conflicts.** PRs #106, #111, and #119 edit the same serializers. PR-2 waits for them.
- **Out of scope.** `PopulatePressRelease` in `Source/Utility/XMLParser.cpp` uses static scratch vectors. It is safe only while key binding loads stay on one thread. The port must not make those loads concurrent.

## Appendix D. Reading list

- `AGENTS.md`, for coding standards, the smoke harness, and the test rules.
- `docs/decisions/0004-xml-backend.md`, the decisions this plan implements.
- `docs/architecture/scene-loading.md`, for the XML and frame phase contracts.
- `docs/architecture/memory.md`, for allocation tracking used in the perf checks.
- `Source/Utility/Headers/XMLParser.h` and `Source/Utility/XMLParser.cpp`, the current XML layer.
- `Source/UnitTests/Test-Engine/XMLParserTests.cpp` and `XMLNodeTests.cpp`, the existing behaviour contract.
