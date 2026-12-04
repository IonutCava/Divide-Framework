<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0004. XML backend: replace Boost property_tree with pugixml

Status: planned. Implementation lands in PR-1 through PR-3 of [the XML property_tree removal plan](../plans/xml-expat-port-plan.md).

## Context

- The engine reads and writes XML through `boost::property_tree`. `Source/Utility/XMLParser.h` declares `SerializerContext::XmlTree` as `boost::property_tree::iptree`, `FileSnapshot::_tree` as `boost::property_tree::ptree`, and the `readXML` and `writeXML` helpers. `Source/Utility/XMLParser.cpp` includes `boost/property_tree/xml_parser.hpp`.
- About 47 engine files and 7 test files name the ptree type or its methods. Serializers across ECS, scene graph, environment, geometry, rendering, video, scenes, physics, editor, and managers take `ptree` parameters.
- The engine's file format relies on `<xmlattr>` for attributes, `<xmlcomment>` for comments, dotted key paths, and repeated `node` children. These conventions are the on-disk contract for about 639 XML files in the repo.
- `boost-property-tree` is declared in `vcpkg.json` and pulls in 15 Boost dependencies.
- `expat` is in `vcpkg.json` and linked through `expat::expat` in `Source/CMakeHelpers/ImportPackages.cmake`. No engine source includes `expat.h`. CEGUI is configured with `ExpatParser` in `Source/ThirdParty/CMakeHelpers/ImportLargeLibs.cmake`.
- Expat is a streaming parser. It builds no tree and writes no XML, so it cannot serve as the read and write backend on its own.
- Trunk `XML::readXML` on malformed input logs through `ERROR_XML_INVALID_FILE` and returns without throwing. It can leave the caller's tree partly filled, because Boost writes into the tree while it parses. The PR-0 golden test asserts only that the read does not throw. PR-1 decides whether `XML::Node` reads leave the target unchanged on error.
- `XML::readXML` formats a localised message on its error path. Unit tests that reach that path need `platformInitRunListener::LocalizationScope`, or they crash in the message lookup.

## Decision

- **D1. Backend.** Use pugixml, available in the vcpkg tree with no runtime dependencies, for both reading and writing. The engine wraps it in `XML::Document` and `XML::Node`. Expat stays linked for CEGUI. tinyxml2 is the fallback if pugixml fails the writer parity check in PR-1.
- **D2. API shape.** `XML::Node` keeps the ptree key grammar: dotted paths, `<xmlattr>` for attributes, and `<xmlcomment>` for comments. Throwing reads become explicit results. The serializer call sites change their type names and their throwing reads, and nothing else.
- **D3. Output.** Unedited XML files keep the bytes Boost writes today. Byte parity is checked against golden hashes captured from trunk before the change.
- **D4. Numbers.** Keep the digits Boost writes today. Changing numeric precision is a separate decision, because it changes saved values.

## Consequences

- Scene, config, key binding, and editor XML keep their on-disk shape. The golden corpus in `Source/UnitTests/Test-Engine/XMLGoldenFixtures/` pins representative shapes.
- A `ptree` to `XML::Node` migration is one wave. No compatibility adapter remains after PR-2, per the migrate-callers-then-delete-legacy-apis rule.
- `XMLParser.cpp` keeps the trimming and non-trimming read modes that already exist. The two modes must survive the port.
- The engine gains a pugixml dependency and loses the `boost-property-tree` dependency. `boost-asio` still needs `boost-headers` and `boost-system`, so the Boost tree shrinks without disappearing.
- Serializer headers that take `XML::Node` include the pugixml-backed header directly. This raises compile-time cost for those translation units, and PR-2 measures it.
