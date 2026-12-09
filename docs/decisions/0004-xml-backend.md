<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0004. XML backend: replace Boost property_tree with pugixml

Status: accepted. PR-1 added the XML utility and PR-2 moves every caller to it. Implementation lands in PR-1 through PR-3 of [the XML property_tree removal plan](../plans/xml-pugixml-port-plan.md).

## Context

- The engine reads and writes XML through `boost::property_tree`. `Source/Utility/Headers/XMLParser.h` declares `SerializerContext::XmlTree` as `boost::property_tree::iptree`, `FileSnapshot::_tree` as `boost::property_tree::ptree`, and the `readXML` and `writeXML` helpers. `Source/Utility/XMLParser.cpp` includes `boost/property_tree/xml_parser.hpp`.
- About 47 engine files and 7 test files name the ptree type or its methods. Serializers across ECS, scene graph, environment, geometry, rendering, video, scenes, physics, editor, and managers take `ptree` parameters.
- Callers address data through property_tree's key grammar: dotted paths, `<xmlattr>` for attributes, `<xmlcomment>` for comments, and repeated `node` children. On disk these are ordinary XML elements, attributes, and comments, in about 639 XML files in the repo.
- Two callers use the case-insensitive `iptree`: `SerializerContext::XmlTree` in `XMLParser.h`, and `GetXmlTree` in `Source/ProjectManager/ProjectManager.cpp`. Their key lookups ignore case today.
- `boost-property-tree` is declared in `vcpkg.json` and pulls in 15 Boost dependencies.
- `expat` is in `vcpkg.json` and linked through `expat::expat` in `Source/CMakeHelpers/ImportPackages.cmake`. No engine source includes `expat.h`. CEGUI is configured with `ExpatParser` in `Source/ThirdParty/CMakeHelpers/ImportLargeLibs.cmake`.
- Expat is a streaming parser. It builds no tree and writes no XML, so it cannot serve as the read and write backend on its own.
- Trunk `XML::readXML` on malformed input logs through `ERROR_XML_INVALID_FILE` and returns without throwing. It can leave the caller's tree partly filled, because Boost writes into the tree while it parses. The PR-0 golden test asserts only that the read does not throw.
- `XML::readXML` formats a localised message on its error path. Unit tests that reach that path need `platformInitRunListener::LocalizationScope`, or they crash in the message lookup.

## Decision

- **D1. Backend.** Use pugixml, available in the vcpkg tree with no runtime dependencies, for both reading and writing. The engine wraps it in `XML::Document` and `XML::Node`. Expat stays linked for CEGUI.
- **D2. API shape.** `XML::Node` has a native, typed API: child lookup by name, iteration over same-named children, attribute lookup, and typed value reads with a default or an `std::optional` result. Reads never throw. `XML::Node` does not parse dotted paths and has no `<xmlattr>` or `<xmlcomment>` keys. Tagged scalars such as `Angle::DEGREES_F` read and write their underlying value.
  - Amended in PR-2: the configuration serializer keeps its `GET_PARAM`, `GET_PARAM_ATTRIB`, `PUT_PARAM`, and `PUT_PARAM_ATTRIB` macros, which have about 340 call sites in `Source/Core/Configuration.cpp`. Each macro stringifies a member expression such as `runtime.targetDisplay`, and `XML::detail::FindMemberPath` and `EnsureMemberPath` in `Source/Utility/Headers/XMLParser.h` walk that member path from the document's root node. The walker splits on `.` only and has no attribute or comment syntax, so it maps C++ member names to element names rather than reintroducing the ptree key grammar. It is internal to `SerializerContext`.
  - Unit tests may use `UnitTests::PutXML` and `UnitTests::GetXML` in `Source/UnitTests/Test-Engine/XMLTestHelpers.h`, which take a member path with an optional `@attribute` suffix, to build and check fixtures briefly. Engine code does not use them.
- **D3. Output.** Saved files must keep their data, not their bytes. Indentation, empty-element form, and float formatting may differ from what Boost writes. Semantic round-trip tests check that save, load, and save again give the same data. One dedicated commit re-saves all repo XML through the new writer, so later diffs show only real edits.
- **D4. Numbers.** Keep the digits Boost writes today. Changing numeric precision is a separate decision, because it changes saved values.
- **D8. No Boost compatibility.** The new reader does not have to read files that only Boost accepts, and Boost does not have to read new files. Boost's behaviour is the baseline for choosing value and whitespace rules, not a contract. Names the engine wrote that are not valid XML change to valid names, and the repo files are converted once. Files outside the repo get no converter. The `XML::Node` API stays close to how callers use ptree today, with typed reads with a default and typed writes, where that does not cost performance or clarity.
- **D5. Case-insensitive lookup.** `XML::Document` has a lookup mode chosen at construction. The default is case-sensitive, as pugixml is. The config serializer and the project manager use the case-insensitive mode, so their lookups behave as `iptree` does today.
- **D6. Failed parse.** A read parses into a temporary document and replaces the target only on success. On a parse error the target is left unchanged, and the error is logged once with the line and column.
- **D7. Allocation.** pugixml allocates through the engine's allocation path, installed with `pugi::set_memory_management_functions`, and records each request through `Memory::RecordExternalRequest` with its own `ExternalAllocationOrigin`. When allocation tracking is enabled, XML loading then shows up in it as described in [Memory and allocation tracking](../architecture/memory.md).

## Consequences

- The benefits are load-time speed, less memory churn while loading, and a lighter dependency tree. Frame time does not change, because XML is read and written only while loading and saving, never in the per-frame update.
- Boost wrote element and attribute names that are not valid XML, such as `<0>` and `<Name__(m)>`, into 471 repo files. pugixml rejects them, so PR-2 changes those writers and converts the repo files once (D8).
- The first save of each file after the switch may change its formatting. The re-save commit absorbs that change for every file in the repo at once.
- Serializers move from ptree key strings to typed node calls. This changes more lines in PR-2 than a type rename, but it removes runtime path parsing and ptree's key quirks from every read.
- No ptree adapter remains when the series ends. Serializers outside the configuration address data through `XML::Node` calls only, so new callers have one way to reach the data. The configuration member-path walker and the test helpers in D2 are the only path-based access, and neither is a general API.
- `XMLParser.cpp` keeps the trimming and non-trimming read modes that already exist. Both modes must survive the port.
- The engine gains a pugixml dependency and loses the `boost-property-tree` dependency. `boost-asio` still needs `boost-headers` and `boost-system`, so the Boost tree shrinks without disappearing.
- Serializer headers forward-declare `XML::Node` and take it by `const` reference. `Source/Utility/Headers/XMLNode.h` forward-declares the pugixml types, so the pugixml header stays inside `Source/Utility/XMLNode.cpp`. `XMLNode.h` itself reaches some broadly included headers, such as `Material.h` and `Scene.h`, through `Source/Utility/Headers/XMLParser.h`.
- The migration edits serializers in terrain, vegetation, particles, and physics. PRs #106, #111, and #119 touch the same files, so PR-2 starts only after those three merge. PR-1 adds new files only, so it does not wait for them.
