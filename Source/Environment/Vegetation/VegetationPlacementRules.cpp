// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/VegetationPlacementRules.h"

#include "Headers/VegetationDescriptor.h"

namespace Divide
{
    namespace
    {
        /// Descriptor names of the placement fields, by PlacementField
        constexpr std::array<std::string_view, to_base( PlacementField::COUNT )> FIELD_NAMES
        {
            "height",
            "slope",
            "hollow",
            "wetness",
            "water",
            "forest",
            "edge",
            "canopy",
            "rock"
        };

        constexpr std::array<std::string_view, to_base( TreeLayer::COUNT )> LAYER_NAMES{ "trees", "undergrowth" };

        /// What each element of `<placement>` may hold. A reader that looks names up one by one cannot see a
        /// misspelt one, so each element is checked against these.
        constexpr std::array<std::string_view, 1u> PLACEMENT_ATTRIBUTES{ "smoothing" };
        constexpr std::array<std::string_view, 9u> PLACEMENT_CHILDREN{ "water", "exclusion", "rock", "forest", "trees", "undergrowth", "treeRule", "grass", "grassRule" };
        constexpr std::array<std::string_view, 7u> FOREST_ATTRIBUTES{ "channelMask", "blur", "wobble", "wobbleSize", "clearings", "clearingSize", "habitatPush" };
        constexpr std::array<std::string_view, 2u> TREES_ATTRIBUTES{ "cellSize", "spacing" };
        constexpr std::array<std::string_view, 10u> TREE_RULE_ATTRIBUTES{ "mesh", "layer", "crownRadius", "clump", "clumpSize", "sizeMin", "sizeMax", "align", "sink", "waterDepth" };
        constexpr std::array<std::string_view, 2u> TREE_RULE_CHILDREN{ "habitat", "size" };
        constexpr std::array<std::string_view, 2u> GRASS_RULE_ATTRIBUTES{ "billboard", "clutter" };
        constexpr std::array<std::string_view, 1u> GRASS_RULE_CHILDREN{ "habitat" };
        constexpr std::array<std::string_view, 5u> EXCLUSION_ATTRIBUTES{ "channelMask", "threshold", "trunkClearance", "trees", "grass" };
        constexpr std::array<std::string_view, 1u> ROCK_ATTRIBUTES{ "channelMask" };
        constexpr std::array<std::string_view, 3u> WATER_ATTRIBUTES{ "level", "reach", "rise" };
        constexpr std::array<std::string_view, 1u> GRASS_ATTRIBUTES{ "sizeMin" };
        constexpr std::array<std::string_view, 3u> GRASS_CHILDREN{ "density", "blades", "size" };
        constexpr std::array<std::string_view, 6u> RESPONSE_ATTRIBUTES{ "field", "zeroBelow", "fullFrom", "fullTo", "zeroAbove", "weight" };

        /// Warns about every attribute and child of node that the rules do not read
        void WarnAboutUnknownNames( const XML::Node& node, const std::span<const std::string_view> attributes, const std::span<const std::string_view> children, const std::string_view source )
        {
            for ( const std::string_view attribute : node.unknownAttributes( attributes ) )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> with an attribute [ {} ] that nothing reads. Names are case sensitive. Ignoring it.", source, node.name(), attribute );
            }
            for ( const XML::Node child : node.unknownChildren( children ) )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> with a child <{}> that nothing reads. Names are case sensitive. Ignoring it.", source, node.name(), child.name() );
            }
        }

        /// The first child of parent called name, or an invalid node without one. Later ones are reported and ignored.
        [[nodiscard]] XML::Node ReadOnlyChild( const XML::Node& parent, const char* name, const std::string_view source )
        {
            XML::Node first{};
            for ( const XML::Node child : parent.children( name ) )
            {
                if ( !first )
                {
                    first = child;
                    continue;
                }
                Console::warnfn( "Vegetation placement in {} has more than one <{}> in its <{}>. Reading the first and ignoring the rest.", source, name, parent.name() );
                break;
            }
            return first;
        }

        /// A bound of a response, or nothing when the node leaves it out or gives no finite number
        [[nodiscard]] std::optional<F32> ReadBound( const XML::Node& node, const char* name )
        {
            const F32 value = ReadVegetationTuning( node.attribute( name ), name, F32_INFINITY );
            return std::isfinite( value ) ? std::optional<F32>{ value } : std::nullopt;
        }

        /// available holds the fields the terrain's own elements give it
        [[nodiscard]] std::optional<PlacementResponse> ReadResponse( const XML::Node& node, const PlacementFieldMask available, const std::string_view source )
        {
            const std::string_view fieldName = node.attribute( "field" ).value_or( "" );
            PlacementResponse response{};
            response._field = PlacementFieldFromName( fieldName );
            if ( response._field == PlacementField::COUNT )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> response to [ {} ], which no field is called. Ignoring the response.", source, node.name(), fieldName );
                return std::nullopt;
            }
            if ( (available & PlacementFieldBit( response._field )) == 0u )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> response to [ {} ], a field this rule cannot read: forest and edge need a <forest> with a mask, rock needs a <rock> with an image, canopy needs a <treeRule> with a crownRadius for a tree, not for undergrowth, and trees, which make the canopy, never read it. Ignoring the response.", source, node.name(), fieldName );
                return std::nullopt;
            }

            WarnAboutUnknownNames( node, RESPONSE_ATTRIBUTES, {}, source );

            const std::optional<F32> zeroBelow = ReadBound( node, "zeroBelow" );
            const std::optional<F32> fullFrom  = ReadBound( node, "fullFrom" );
            const std::optional<F32> fullTo    = ReadBound( node, "fullTo" );
            const std::optional<F32> zeroAbove = ReadBound( node, "zeroAbove" );
            if ( !zeroBelow && !fullFrom && !fullTo && !zeroAbove )
            {
                // Kept, it would count as the terrain answering for this field while changing nothing
                Console::warnfn( "Vegetation placement in {} has a <{}> response to [ {} ] without a bound, which answers the same everywhere. Ignoring the response.", source, node.name(), fieldName );
                return std::nullopt;
            }
            // A side with one bound steps at it and a side with none stays open
            response._zeroBelow = zeroBelow.value_or( fullFrom.value_or( response._zeroBelow ) );
            response._fullFrom  = fullFrom.value_or( zeroBelow.value_or( response._fullFrom ) );
            response._fullTo    = fullTo.value_or( zeroAbove.value_or( response._fullTo ) );
            response._zeroAbove = zeroAbove.value_or( fullTo.value_or( response._zeroAbove ) );

            const F32 orderedFullFrom  = std::max( response._fullFrom, response._zeroBelow );
            const F32 orderedFullTo    = std::max( response._fullTo, orderedFullFrom );
            const F32 orderedZeroAbove = std::max( response._zeroAbove, orderedFullTo );
            if ( orderedFullFrom != response._fullFrom || orderedFullTo != response._fullTo || orderedZeroAbove != response._zeroAbove )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> response to [ {} ] whose bounds are out of order. Raising the later ones to follow the earlier ones.", source, node.name(), fieldName );
                response._fullFrom  = orderedFullFrom;
                response._fullTo    = orderedFullTo;
                response._zeroAbove = orderedZeroAbove;
            }

            response._weight = ClampVegetationTuning( "weight", ReadVegetationTuning( node.attribute( "weight" ), "weight", 1.f ), 1.f, 0.f, 1.f, source );
            return response;
        }

        void ReadResponses( const XML::Node& ruleNode, const char* kind, PlacementResponses& responsesOut, const PlacementFieldMask available, const std::string_view source )
        {
            for ( const XML::Node node : ruleNode.children( kind ) )
            {
                if ( responsesOut.size() == MAX_PLACEMENT_RESPONSES )
                {
                    Console::warnfn( "Vegetation placement in {} lists more than {} <{}> responses for one rule. Ignoring the rest.", source, MAX_PLACEMENT_RESPONSES, kind );
                    return;
                }
                if ( const std::optional<PlacementResponse> response = ReadResponse( node, available, source ) )
                {
                    responsesOut.push_back( *response );
                }
            }
        }

        /// A yes or no attribute, or the fallback when the node leaves it out or gives neither
        [[nodiscard]] bool ReadFlag( const XML::Node& node, const char* name, const bool fallback, const std::string_view source )
        {
            const std::optional<std::string_view> text = node.attribute( name );
            if ( !text )
            {
                return fallback;
            }
            bool value = fallback;
            if ( !XML::ParseValue( *text, value ) )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> whose [ {} ] is [ {} ], which is neither true nor false. Using [ {} ].", source, node.name(), name, *text, fallback );
                return fallback;
            }
            return value;
        }

        /// An image's RGBA bit mask, or nothing, with a warning, for one that selects no channel
        [[nodiscard]] std::optional<U8> ReadChannelMask( const XML::Node& node, const U8 fallback, const std::string_view file, const std::string_view source )
        {
            const F32 channelMask = ReadVegetationTuning( node.attribute( "channelMask" ), "channelMask", to_F32( fallback ) );
            if ( channelMask < 1.f || channelMask > 15.f || channelMask != std::floor( channelMask ) )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> [ {} ] whose channelMask selects no channel: it must be an RGBA bit mask from 1 to 15. Ignoring it.", source, node.name(), file );
                return std::nullopt;
            }
            return to_U8( channelMask );
        }

        /// The slot a rule names from one, counted from zero, or nothing, with a warning, when name gives no slot
        [[nodiscard]] std::optional<U8> ReadSlot( const XML::Node& node, const char* name, const std::string_view source )
        {
            const F32 slot = ReadVegetationTuning( node.attribute( name ), name, 0.f );
            if ( slot < 1.f || slot > 255.f || slot != std::floor( slot ) )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> whose [ {} ] names no slot: it must be a whole number from 1. Ignoring the rule.", source, node.name(), name );
                return std::nullopt;
            }
            return to_U8( slot - 1.f );
        }

        void ReadForest( const XML::Node& placement, ForestSettings& forestOut, const std::string_view source )
        {
            const XML::Node node = ReadOnlyChild( placement, "forest", source );
            if ( !node )
            {
                return;
            }
            WarnAboutUnknownNames( node, FOREST_ATTRIBUTES, {}, source );

            ForestSettings forest{};
            forest._file = string{ node.text() };
            if ( forest._file.empty() )
            {
                Console::warnfn( "Vegetation placement in {} has a <forest> that names no mask. Ignoring it.", source );
                return;
            }
            const std::optional<U8> channelMask = ReadChannelMask( node, forest._channelMask, forest._file, source );
            if ( !channelMask )
            {
                return;
            }
            forest._channelMask = *channelMask;

            const auto read = [&node, &source]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
            {
                return ClampVegetationTuning( name,                                                           //name
                                              ReadVegetationTuning( node.attribute( name ), name, fallback ), //value
                                              fallback,                                                       //fallback
                                              minValue,                                                       //minValue
                                              maxValue,                                                       //maxValue
                                              source );                                                       //source
            };
            forest._blur         = read( "blur", forest._blur, 0.f, ForestSettings::MAX_BLUR );
            forest._wobble       = read( "wobble", forest._wobble, 0.f, ForestSettings::MAX_WOBBLE );
            forest._wobbleSize   = read( "wobbleSize", forest._wobbleSize, ForestSettings::MIN_FEATURE_SIZE, ForestSettings::MAX_FEATURE_SIZE );
            forest._clearings    = read( "clearings", forest._clearings, 0.f, 1.f );
            forest._clearingSize = read( "clearingSize", forest._clearingSize, ForestSettings::MIN_FEATURE_SIZE, ForestSettings::MAX_FEATURE_SIZE );
            forest._habitatPush  = read( "habitatPush", forest._habitatPush, 0.f, ForestSettings::MAX_HABITAT_PUSH );
            forest._enabled = true;
            forestOut = MOV( forest );
        }

        /// The layer a `<treeRule>` names, or the trees for one that names none it can read
        [[nodiscard]] TreeLayer ReadTreeLayer( const XML::Node& node, const std::string_view source )
        {
            const std::string_view name = node.attribute( "layer" ).value_or( LAYER_NAMES[to_base( TreeLayer::TREES )] );
            for ( U8 i = 0u; i < to_base( TreeLayer::COUNT ); ++i )
            {
                if ( LAYER_NAMES[i] == name )
                {
                    return static_cast<TreeLayer>( i );
                }
            }
            Console::warnfn( "Vegetation placement in {} has a <treeRule> with a layer [ {} ] that is neither trees nor undergrowth. Reading it as trees.", source, name );
            return TreeLayer::TREES;
        }

        void ReadTreeLayout( const XML::Node& placement, const char* name, TreeLayoutSettings& layoutInOut, const std::string_view source )
        {
            const XML::Node node = ReadOnlyChild( placement, name, source );
            if ( !node )
            {
                return;
            }
            WarnAboutUnknownNames( node, TREES_ATTRIBUTES, {}, source );
            const auto read = [&node, &source]( const char* attribute, const F32 fallback, const F32 minValue, const F32 maxValue )
            {
                return ClampVegetationTuning( attribute,                                                                //name
                                              ReadVegetationTuning( node.attribute( attribute ), attribute, fallback ), //value
                                              fallback,                                                                 //fallback
                                              minValue,                                                                 //minValue
                                              maxValue,                                                                 //maxValue
                                              source );                                                                 //source
            };
            layoutInOut._cellSize = read( "cellSize", layoutInOut._cellSize, TreeLayoutSettings::MIN_CELL_SIZE, TreeLayoutSettings::MAX_CELL_SIZE );
            layoutInOut._spacing  = read( "spacing", layoutInOut._spacing, 0.f, TreeLayoutSettings::MAX_SPACING );
        }

        /// available holds the fields the terrain has before any tree stands
        void ReadTreeRules( const XML::Node& placement, TreePlacementRules& rulesOut, const PlacementFieldMask available, const std::string_view source )
        {
            for ( const XML::Node node : placement.children( "treeRule" ) )
            {
                if ( rulesOut.size() == MAX_PLACEMENT_TREE_RULES )
                {
                    Console::warnfn( "Vegetation placement in {} lists more than {} <treeRule> elements. Ignoring the rest.", source, MAX_PLACEMENT_TREE_RULES );
                    return;
                }
                WarnAboutUnknownNames( node, TREE_RULE_ATTRIBUTES, TREE_RULE_CHILDREN, source );

                const std::optional<U8> mesh = ReadSlot( node, "mesh", source );
                if ( !mesh )
                {
                    continue;
                }
                if ( std::ranges::any_of( rulesOut, [&mesh]( const TreePlacementRule& rule ) { return rule._mesh == *mesh; } ) )
                {
                    Console::warnfn( "Vegetation placement in {} has more than one <treeRule> for mesh {}. Reading the first and ignoring the rest.", source, *mesh + 1u );
                    continue;
                }
                TreePlacementRule rule{};
                rule._mesh = *mesh;
                const auto read = [&node, &source]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
                {
                    return ClampVegetationTuning( name,                                                           //name
                                                  ReadVegetationTuning( node.attribute( name ), name, fallback ), //value
                                                  fallback,                                                       //fallback
                                                  minValue,                                                       //minValue
                                                  maxValue,                                                       //maxValue
                                                  source );                                                       //source
                };
                rule._crownRadius = read( "crownRadius", rule._crownRadius, 0.f, TreePlacementRule::MAX_CROWN_RADIUS );
                rule._clump       = read( "clump", rule._clump, 0.f, 1.f );
                rule._clumpSize   = read( "clumpSize", rule._clumpSize, TreePlacementRule::MIN_CLUMP_SIZE, TreePlacementRule::MAX_CLUMP_SIZE );
                rule._sizeMin     = read( "sizeMin", rule._sizeMin, TreePlacementRule::MIN_SIZE, Config::Vegetation::TREE_MAX_SIZE );
                rule._sizeMax     = read( "sizeMax", rule._sizeMax, rule._sizeMin, Config::Vegetation::TREE_MAX_SIZE );
                rule._layer       = ReadTreeLayer( node, source );
                if ( rule._layer == TreeLayer::UNDERGROWTH )
                {
                    rule._align      = read( "align", rule._align, 0.f, 1.f );
                    rule._sink       = read( "sink", rule._sink, 0.f, TreePlacementRule::MAX_SINK );
                    rule._waterDepth = read( "waterDepth", rule._waterDepth, 0.f, TreePlacementRule::MAX_WATER_DEPTH );
                }
                else if ( node.attribute( "align" ).has_value() || node.attribute( "sink" ).has_value() || node.attribute( "waterDepth" ).has_value() )
                {
                    Console::warnfn( "Vegetation placement in {} aligns or sinks mesh {} or stands it in water, but the mesh is no undergrowth. Trees stand upright on dry ground. Ignoring it.", source, *mesh + 1u );
                }
                ReadResponses( node, "habitat", rule._habitat, available, source );
                ReadResponses( node, "size", rule._size, available, source );
                rulesOut.push_back( MOV( rule ) );
            }
        }

        void ReadGrassSlotRules( const XML::Node& placement, GrassSlotRules& rulesOut, const PlacementFieldMask available, const std::string_view source )
        {
            for ( const XML::Node node : placement.children( "grassRule" ) )
            {
                if ( rulesOut.size() == MAX_PLACEMENT_GRASS_SLOT_RULES )
                {
                    Console::warnfn( "Vegetation placement in {} lists more than {} <grassRule> elements. Ignoring the rest.", source, MAX_PLACEMENT_GRASS_SLOT_RULES );
                    return;
                }
                WarnAboutUnknownNames( node, GRASS_RULE_ATTRIBUTES, GRASS_RULE_CHILDREN, source );

                const bool billboard = node.attribute( "billboard" ).has_value();
                const bool clutter = node.attribute( "clutter" ).has_value();
                if ( billboard == clutter )
                {
                    Console::warnfn( "Vegetation placement in {} has a <grassRule> that names {}: it must name one. Ignoring the rule.", source, billboard ? "both a billboard and a clutter card" : "neither a billboard nor a clutter card" );
                    continue;
                }
                const std::optional<U8> slot = ReadSlot( node, clutter ? "clutter" : "billboard", source );
                if ( !slot )
                {
                    continue;
                }
                if ( std::ranges::any_of( rulesOut, [&slot, clutter]( const GrassSlotRule& rule ) { return rule._slot == *slot && rule._clutter == clutter; } ) )
                {
                    Console::warnfn( "Vegetation placement in {} has more than one <grassRule> for {} {}. Reading the first and ignoring the rest.", source, clutter ? "clutter card" : "billboard", *slot + 1u );
                    continue;
                }

                GrassSlotRule rule{};
                rule._slot = *slot;
                rule._clutter = clutter;
                ReadResponses( node, "habitat", rule._habitat, available, source );
                if ( rule._habitat.empty() )
                {
                    Console::warnfn( "Vegetation placement in {} has a <grassRule> for {} {} without a <habitat> response it can read. Ignoring the rule.", source, clutter ? "clutter card" : "billboard", *slot + 1u );
                    continue;
                }
                rulesOut.push_back( MOV( rule ) );
            }
        }

        void ReadExclusions( const XML::Node& placement, PlacementExclusions& exclusionsOut, const std::string_view source )
        {
            for ( const XML::Node node : placement.children( "exclusion" ) )
            {
                if ( exclusionsOut.size() == MAX_PLACEMENT_EXCLUSIONS )
                {
                    Console::warnfn( "Vegetation placement in {} lists more than {} <exclusion> maps. Ignoring the rest.", source, MAX_PLACEMENT_EXCLUSIONS );
                    return;
                }
                WarnAboutUnknownNames( node, EXCLUSION_ATTRIBUTES, {}, source );

                PlacementExclusion exclusion{};
                exclusion._file = string{ node.text() };
                if ( exclusion._file.empty() )
                {
                    Console::warnfn( "Vegetation placement in {} has an <exclusion> that names no image. Ignoring it.", source );
                    continue;
                }

                const std::optional<U8> channelMask = ReadChannelMask( node, exclusion._channelMask, exclusion._file, source );
                if ( !channelMask )
                {
                    continue;
                }
                exclusion._channelMask = *channelMask;

                exclusion._trees = ReadFlag( node, "trees", exclusion._trees, source );
                exclusion._grass = ReadFlag( node, "grass", exclusion._grass, source );
                if ( !exclusion._trees && !exclusion._grass )
                {
                    Console::warnfn( "Vegetation placement in {} has an <exclusion> [ {} ] that excludes neither trees nor grass. Ignoring it.", source, exclusion._file );
                    continue;
                }

                const F32 threshold = ReadVegetationTuning( node.attribute( "threshold" ), "threshold", exclusion._threshold );
                exclusion._threshold = ClampVegetationTuning( "threshold", threshold, exclusion._threshold, PlacementExclusion::MIN_THRESHOLD, 1.f, source );
                const F32 trunkClearance = ReadVegetationTuning( node.attribute( "trunkClearance" ), "trunkClearance", exclusion._trunkClearance );
                exclusion._trunkClearance = ClampVegetationTuning( "trunkClearance", trunkClearance, exclusion._trunkClearance, 0.f, PlacementExclusion::MAX_TRUNK_CLEARANCE, source );
                exclusionsOut.push_back( MOV( exclusion ) );
            }
        }

        void ReadRockMaps( const XML::Node& placement, PlacementRockMaps& rocksOut, const std::string_view source )
        {
            for ( const XML::Node node : placement.children( "rock" ) )
            {
                if ( rocksOut.size() == MAX_PLACEMENT_ROCK_MAPS )
                {
                    Console::warnfn( "Vegetation placement in {} lists more than {} <rock> maps. Ignoring the rest.", source, MAX_PLACEMENT_ROCK_MAPS );
                    return;
                }
                WarnAboutUnknownNames( node, ROCK_ATTRIBUTES, {}, source );

                PlacementRockMap rock{};
                rock._file = string{ node.text() };
                if ( rock._file.empty() )
                {
                    Console::warnfn( "Vegetation placement in {} has a <rock> that names no image. Ignoring it.", source );
                    continue;
                }
                const std::optional<U8> channelMask = ReadChannelMask( node, rock._channelMask, rock._file, source );
                if ( !channelMask )
                {
                    continue;
                }
                rock._channelMask = *channelMask;
                rocksOut.push_back( MOV( rock ) );
            }
        }

        void HashValue( U64& hashInOut, const F32 value ) noexcept
        {
            hashInOut = (hashInOut ^ std::bit_cast<U32>( value )) * prime_64_const;
        }

        /// The exclusion sources that keep one kind of vegetation off the ground. A source's image is part of the
        /// placement's source hash, not of this one.
        void HashExclusions( U64& hashInOut, const PlacementExclusions& exclusions, const bool trees ) noexcept
        {
            for ( const PlacementExclusion& exclusion : exclusions )
            {
                if ( !(trees ? exclusion._trees : exclusion._grass) )
                {
                    continue;
                }
                hashInOut = _ID( exclusion._file.c_str(), hashInOut );
                hashInOut = (hashInOut ^ exclusion._channelMask) * prime_64_const;
                HashValue( hashInOut, exclusion._threshold );
                // Only trunks read the clearance
                if ( trees )
                {
                    HashValue( hashInOut, exclusion._trunkClearance );
                }
            }
        }

        /// The maps that paint a terrain's rock. As with the exclusions, their images are part of the source hash.
        void HashRockMaps( U64& hashInOut, const PlacementRockMaps& rocks ) noexcept
        {
            for ( const PlacementRockMap& rock : rocks )
            {
                hashInOut = _ID( rock._file.c_str(), hashInOut );
                hashInOut = (hashInOut ^ rock._channelMask) * prime_64_const;
            }
        }

        void HashResponses( U64& hashInOut, const PlacementResponses& responses ) noexcept
        {
            hashInOut = (hashInOut ^ responses.size()) * prime_64_const;
            for ( const PlacementResponse& response : responses )
            {
                hashInOut = (hashInOut ^ to_base( response._field )) * prime_64_const;
                HashValue( hashInOut, response._zeroBelow );
                HashValue( hashInOut, response._fullFrom );
                HashValue( hashInOut, response._fullTo );
                HashValue( hashInOut, response._zeroAbove );
                HashValue( hashInOut, response._weight );
            }
        }

        void HashForest( U64& hashInOut, const ForestSettings& forest ) noexcept
        {
            const ForestSettings defaults{};
            hashInOut = _ID( forest._file.c_str(), hashInOut );
            hashInOut = (hashInOut ^ forest._channelMask) * prime_64_const;
            // The fields' resolution decides what the forest is at a point
            hashInOut = (hashInOut ^ Config::Terrain::ENVIRONMENT_FIELD_SIZE) * prime_64_const;
            for ( const U32 salt : { Config::Vegetation::FOREST_WOBBLE_SALT, Config::Vegetation::FOREST_CLEARING_SALT } )
            {
                hashInOut = (hashInOut ^ salt) * prime_64_const;
            }
            HashValue( hashInOut, forest._blur );
            HashValue( hashInOut, forest._wobble );
            // Only an edge that wanders reads how far apart its bends are, and only clearings read their spacing
            HashValue( hashInOut, forest._wobble > 0.f ? forest._wobbleSize : defaults._wobbleSize );
            HashValue( hashInOut, forest._clearings );
            HashValue( hashInOut, forest._clearings > 0.f ? forest._clearingSize : defaults._clearingSize );
            HashValue( hashInOut, forest._habitatPush );
        }

        [[nodiscard]] PlacementFieldMask FieldsOf( const PlacementResponses& responses ) noexcept
        {
            PlacementFieldMask fields = 0u;
            for ( const PlacementResponse& response : responses )
            {
                fields |= PlacementFieldBit( response._field );
            }
            return fields;
        }

        /// Zero below edge0, one above edge1 and a smooth rise between them
        [[nodiscard]] F32 SmoothRise( const F32 edge0, const F32 edge1, const F32 value ) noexcept
        {
            const F32 t = std::clamp( (value - edge0) / (edge1 - edge0), 0.f, 1.f );
            return t * t * (3.f - 2.f * t);
        }
    }

    PlacementFieldMask VegetationPlacementRules::grassFields() const noexcept
    {
        PlacementFieldMask fields = FieldsOf( _grass._density ) | FieldsOf( _grass._blades ) | FieldsOf( _grass._size );
        for ( const GrassSlotRule& rule : _grass._slots )
        {
            fields |= FieldsOf( rule._habitat );
        }
        return fields;
    }

    PlacementFieldMask VegetationPlacementRules::treeFields() const noexcept
    {
        PlacementFieldMask fields = 0u;
        for ( const TreePlacementRule& rule : _trees )
        {
            fields |= FieldsOf( rule._habitat ) | FieldsOf( rule._size );
        }
        return fields;
    }

    bool VegetationPlacementRules::readsRock() const noexcept
    {
        return _enabled && ((grassFields() | treeFields()) & PlacementFieldBit( PlacementField::ROCK )) != 0u;
    }

    bool VegetationPlacementRules::grassFollowsTrees() const noexcept
    {
        const PlacementFieldMask fields = grassFields();
        return (fields & PlacementFieldBit( PlacementField::CANOPY )) != 0u ||
               ((fields & FOREST_PLACEMENT_FIELDS) != 0u && _forest._enabled && _forest._habitatPush > 0.f);
    }

    bool VegetationPlacementRules::growsUndergrowth() const noexcept
    {
        return _enabled && std::ranges::any_of( _trees, []( const TreePlacementRule& rule ) { return rule._layer == TreeLayer::UNDERGROWTH; } );
    }

    VegetationPlacementRules VegetationPlacementRules::withoutUndergrowth() const
    {
        VegetationPlacementRules rules = *this;
        erase_if( rules._trees, []( const TreePlacementRule& rule ) { return rule._layer == TreeLayer::UNDERGROWTH; } );
        return rules;
    }

    TreeLayer VegetationPlacementRules::layer( const U32 mesh ) const noexcept
    {
        for ( const TreePlacementRule& rule : _trees )
        {
            if ( rule._mesh == mesh )
            {
                return rule._layer;
            }
        }
        return TreeLayer::TREES;
    }

    F32 VegetationPlacementRules::sink( const U32 mesh ) const noexcept
    {
        const auto rule = std::ranges::find( _trees, to_U8( mesh ), &TreePlacementRule::_mesh );
        return rule != std::end( _trees ) ? rule->_sink : 0.f;
    }

    F32 VegetationPlacementRules::crownRadius( const U32 mesh ) const noexcept
    {
        for ( const TreePlacementRule& rule : _trees )
        {
            if ( rule._mesh == mesh )
            {
                return rule._layer == TreeLayer::TREES ? rule._crownRadius : 0.f;
            }
        }
        return 0.f;
    }

    PlacementFieldGrids TerrainFieldGrids( const TerrainFields& fields ) noexcept
    {
        PlacementFieldGrids grids{};
        grids[to_base( PlacementField::HEIGHT )]  = &fields[TerrainField::HEIGHT];
        grids[to_base( PlacementField::SLOPE )]   = &fields[TerrainField::SLOPE];
        grids[to_base( PlacementField::HOLLOW )]  = &fields[TerrainField::HOLLOW];
        grids[to_base( PlacementField::WETNESS )] = &fields[TerrainField::WETNESS];
        grids[to_base( PlacementField::WATER )]   = &fields[TerrainField::WATER];
        return grids;
    }

    std::string_view PlacementFieldName( const PlacementField field ) noexcept
    {
        return field < PlacementField::COUNT ? FIELD_NAMES[to_base( field )] : std::string_view{};
    }

    PlacementField PlacementFieldFromName( const std::string_view name ) noexcept
    {
        for ( U8 i = 0u; i < to_base( PlacementField::COUNT ); ++i )
        {
            if ( FIELD_NAMES[i] == name )
            {
                return static_cast<PlacementField>( i );
            }
        }
        return PlacementField::COUNT;
    }

    VegetationPlacementRules ReadVegetationPlacementRules( const XML::Node& vegetationNode, const std::string_view source )
    {
        VegetationPlacementRules rules{};
        const XML::Node placement = vegetationNode.child( "placement" );
        if ( !placement )
        {
            return rules;
        }
        rules._enabled = true;

        const auto read = [&source]( const XML::Node& node, const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
        {
            return ClampVegetationTuning( name,                                                           //name
                                          ReadVegetationTuning( node.attribute( name ), name, fallback ), //value
                                          fallback,                                                       //fallback
                                          minValue,                                                       //minValue
                                          maxValue,                                                       //maxValue
                                          source );                                                       //source
        };

        WarnAboutUnknownNames( placement, PLACEMENT_ATTRIBUTES, PLACEMENT_CHILDREN, source );
        if ( placement.nextSibling( "placement" ) )
        {
            Console::warnfn( "Vegetation placement in {} has more than one <placement>. Reading the first and ignoring the rest.", source );
        }

        TerrainFieldSettings& fields = rules._fields;
        fields._smoothing = read( placement, "smoothing", fields._smoothing, TerrainFieldSettings::MIN_SMOOTHING, TerrainFieldSettings::MAX_SMOOTHING );
        if ( const XML::Node water = ReadOnlyChild( placement, "water", source ) )
        {
            WarnAboutUnknownNames( water, WATER_ATTRIBUTES, {}, source );
            fields._hasWater   = true;
            fields._waterLevel = read( water, "level", fields._waterLevel, F32_LOWEST, F32_MAX );
            fields._waterReach = read( water, "reach", fields._waterReach, TerrainFieldSettings::MIN_WATER_FADE, F32_MAX );
            fields._waterRise  = read( water, "rise", fields._waterRise, TerrainFieldSettings::MIN_WATER_FADE, F32_MAX );
        }
        ReadExclusions( placement, rules._exclusions, source );
        ReadRockMaps( placement, rules._rocks, source );
        ReadForest( placement, rules._forest, source );
        ReadTreeLayout( placement, "trees", rules._treeLayout, source );
        ReadTreeLayout( placement, "undergrowth", rules._undergrowthLayout, source );

        // Rules answer to what the elements above give the terrain, wherever they stand in the file
        PlacementFieldMask available = TERRAIN_PLACEMENT_FIELDS;
        if ( rules._forest._enabled )
        {
            available |= FOREST_PLACEMENT_FIELDS;
        }
        if ( !rules._rocks.empty() )
        {
            available |= PlacementFieldBit( PlacementField::ROCK );
        }
        ReadTreeRules( placement, rules._trees, available, source );
        if ( std::ranges::any_of( rules._trees, []( const TreePlacementRule& rule ) { return rule._layer == TreeLayer::TREES && rule._crownRadius > 0.f; } ) )
        {
            available |= PlacementFieldBit( PlacementField::CANOPY );
        }

        if ( const XML::Node grass = ReadOnlyChild( placement, "grass", source ) )
        {
            WarnAboutUnknownNames( grass, GRASS_ATTRIBUTES, GRASS_CHILDREN, source );
            rules._grass._sizeMin = read( grass, "sizeMin", rules._grass._sizeMin, GrassPlacementRules::MIN_SIZE, 1.f );
            ReadResponses( grass, "density", rules._grass._density, available, source );
            ReadResponses( grass, "blades", rules._grass._blades, available, source );
            ReadResponses( grass, "size", rules._grass._size, available, source );
        }
        ReadGrassSlotRules( placement, rules._grass._slots, available, source );
        return rules;
    }

    void AssignTreeRules( VegetationPlacementRules& rulesInOut, const std::span<const U8> meshNumbers, const std::string_view source )
    {
        TreePlacementRules assigned{};
        for ( const TreePlacementRule& rule : rulesInOut._trees )
        {
            const auto number = std::ranges::find( meshNumbers, rule._mesh );
            if ( number == meshNumbers.end() )
            {
                Console::warnfn( "Vegetation placement in {} has a <treeRule> for mesh {}, but the terrain names no <treeMesh{}>. Ignoring the rule.", source, rule._mesh + 1u, rule._mesh + 1u );
                continue;
            }
            assigned.push_back( rule );
            assigned.back()._mesh = to_U8( std::distance( meshNumbers.begin(), number ) );
        }
        rulesInOut._trees = MOV( assigned );
    }

    void WarnAboutUnusedPlacementRules( const VegetationPlacementRules& rules, const size_t billboardCount, const size_t clutterCount, const std::string_view source )
    {
        for ( const GrassSlotRule& rule : rules._grass._slots )
        {
            const size_t count = rule._clutter ? clutterCount : billboardCount;
            if ( rule._slot >= count )
            {
                Console::warnfn( "Vegetation placement in {} has a <grassRule> for {} {}, but the terrain names {} of them. The rule does nothing.", source, rule._clutter ? "clutter card" : "billboard", rule._slot + 1u, count );
            }
        }
    }

    void ResolveGrassSlotRules( VegetationPlacementRules& rulesInOut, const size_t billboardCount, const size_t clutterCount )
    {
        GrassSlotRules& rules = rulesInOut._grass._slots;
        erase_if( rules, [billboardCount, clutterCount]( const GrassSlotRule& rule ) { return rule._slot >= (rule._clutter ? clutterCount : billboardCount); } );

        const auto isLastBillboard = [billboardCount]( const GrassSlotRule& rule ) { return !rule._clutter && rule._slot + 1u == billboardCount; };
        const auto last = std::ranges::find_if( rules, isLastBillboard );
        if ( last == rules.end() )
        {
            return;
        }
        GrassSlotRule repeated = *last;
        for ( size_t slot = billboardCount; slot < MAX_GRASS_BILLBOARDS; ++slot )
        {
            repeated._slot = to_U8( slot );
            rules.push_back( repeated );
        }
    }

    U64 HashGrassPlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept
    {
        // v2: ground at or below the water level and excluded ground grow nothing
        hash = _ID( "grass-placement-rules-v2", hash );
        // The fields' resolution decides what a rule reads at a point
        hash = (hash ^ Config::Terrain::ENVIRONMENT_FIELD_SIZE) * prime_64_const;
        hash = (hash ^ (rules._fields._hasWater ? 1u : 0u)) * prime_64_const;
        HashValue( hash, rules._fields._smoothing );
        if ( rules._fields._hasWater )
        {
            HashValue( hash, rules._fields._waterLevel );
            HashValue( hash, rules._fields._waterReach );
            HashValue( hash, rules._fields._waterRise );
        }
        HashResponses( hash, rules._grass._density );
        HashResponses( hash, rules._grass._size );
        // Only size responses read the smallest size
        HashValue( hash, rules._grass._size.empty() ? GrassPlacementRules{}._sizeMin : rules._grass._sizeMin );
        HashExclusions( hash, rules._exclusions, false );
        // Terrains without the rules below keep the hash they had before those rules existed
        if ( !rules._grass._blades.empty() )
        {
            hash = _ID( "blades", hash );
            HashResponses( hash, rules._grass._blades );
        }
        for ( const GrassSlotRule& rule : rules._grass._slots )
        {
            hash = (hash ^ (to_U32( rule._slot ) << 1u | (rule._clutter ? 1u : 0u))) * prime_64_const;
            HashResponses( hash, rule._habitat );
        }
        if ( (rules.grassFields() & PlacementFieldBit( PlacementField::ROCK )) != 0u )
        {
            HashRockMaps( hash, rules._rocks );
        }
        if ( rules.grassFollowsTrees() )
        {
            // Whatever moves a tree, or the forest's edge, moves the grass that answers to it
            hash = HashTreePlacementRules( rules.withoutUndergrowth(), hash );
        }
        else if ( (rules.grassFields() & FOREST_PLACEMENT_FIELDS) != 0u && rules._forest._enabled )
        {
            HashForest( hash, rules._forest );
        }
        return hash;
    }

    U64 HashTreePlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept
    {
        // v2: trees stand on the tree lattice, by the rules of their meshes
        hash = _ID( "tree-placement-rules-v2", hash );
        hash = (hash ^ Config::Terrain::ENVIRONMENT_FIELD_SIZE) * prime_64_const;
        // The engine's own settings move trees as a terrain's do, so tuning one must not load what the old one placed.
        // Anything else that moves a tree, the constants beside the code that builds the fields included, needs a new version above.
        for ( const U64 salt : { Config::Vegetation::TREE_LATTICE_SALT,
                                 Config::Vegetation::TREE_SPECIES_RULE_SALT,
                                 Config::Vegetation::TREE_SIZE_RULE_SALT,
                                 Config::Vegetation::TREE_SPIN_SALT,
                                 Config::Vegetation::FOREST_RULE_SALT,
                                 to_U64( Config::Vegetation::TREE_CLUMP_SALT ) } )
        {
            hash = (hash ^ salt) * prime_64_const;
        }
        for ( const F32 value : { Config::Vegetation::TREE_SLOPE_LIMIT_DEGREES,
                                  rules._treeLayout._leastDistance,
                                  Config::Vegetation::TREE_JITTER_SHARE,
                                  Config::Vegetation::TREE_SIZE_VARIATION,
                                  // The largest size of a mesh without a rule, which the loop over the rules below never sees
                                  Config::Vegetation::TREE_MAX_SIZE,
                                  Config::Vegetation::TREE_CLUMP_OCTAVES } )
        {
            HashValue( hash, value );
        }
        // A mesh without a habitat reads the slope, so the smoothing always counts
        HashValue( hash, rules._fields._smoothing );
        HashValue( hash, rules._treeLayout._cellSize );
        HashValue( hash, rules._treeLayout._spacing );
        for ( const TreePlacementRule& rule : rules._trees )
        {
            const TreePlacementRule defaults{};
            hash = (hash ^ rule._mesh) * prime_64_const;
            HashResponses( hash, rule._habitat );
            HashResponses( hash, rule._size );
            HashValue( hash, rule._crownRadius );
            HashValue( hash, rule._sizeMin );
            HashValue( hash, rule._sizeMax );
            HashValue( hash, rule._clump );
            // Only a mesh that gathers in stands reads how far apart they are
            HashValue( hash, rule._clump > 0.f ? rule._clumpSize : defaults._clumpSize );
            // Terrains without undergrowth keep the hash they had before it existed
            if ( rule._layer == TreeLayer::UNDERGROWTH )
            {
                hash = _ID( "undergrowth", hash );
                HashValue( hash, rule._align );
                HashValue( hash, rule._sink );
                if ( rule._waterDepth > 0.f )
                {
                    hash = _ID( "waterDepth", hash );
                    HashValue( hash, rule._waterDepth );
                }
            }
        }
        if ( rules.growsUndergrowth() )
        {
            HashValue( hash, rules._undergrowthLayout._cellSize );
            HashValue( hash, rules._undergrowthLayout._spacing );
            HashValue( hash, rules._undergrowthLayout._leastDistance );
            HashValue( hash, Config::Vegetation::UNDERGROWTH_TRUNK_CLEARANCE );
            hash = (hash ^ Config::Vegetation::UNDERGROWTH_RULE_SALT) * prime_64_const;
            hash = (hash ^ Config::Vegetation::UNDERGROWTH_LATTICE_SALT) * prime_64_const;
        }
        hash = (hash ^ (rules._fields._hasWater ? 1u : 0u)) * prime_64_const;
        if ( rules._fields._hasWater )
        {
            HashValue( hash, rules._fields._waterLevel );
            if ( (rules.treeFields() & PlacementFieldBit( PlacementField::WETNESS )) != 0u )
            {
                HashValue( hash, rules._fields._waterReach );
                HashValue( hash, rules._fields._waterRise );
            }
        }
        HashExclusions( hash, rules._exclusions, true );
        // Terrains whose trees do not answer to rock keep the hash they had before rock maps existed
        if ( (rules.treeFields() & PlacementFieldBit( PlacementField::ROCK )) != 0u )
        {
            HashRockMaps( hash, rules._rocks );
        }
        // Terrains without a forest keep the hash they had before forests existed
        if ( rules._forest._enabled )
        {
            HashForest( hash, rules._forest );
        }
        return hash;
    }

    ForestFields BuildForestFields( const ScalarField& mask, const float2 texelSize, const ForestSettings& settings, const ScalarField* habitat )
    {
        // The share of blurred paint from which forest starts and at which it is whole. The wobble and the habitat
        // together push the paint by no more than the first, so solid paint stays forest and bare ground stays bare away from the edge.
        constexpr F32 FOREST_START = 0.35f;
        constexpr F32 FOREST_WHOLE = 0.65f;
        // The upper part of the noise becomes clearings, as it becomes patches for clutter
        constexpr F32 CLEARING_EDGE = 0.6f;
        constexpr F32 CLEARING_CORE = 0.85f;

        ForestFields fields{};
        fields._forest = mask;
        const F32 meanTexel = (texelSize.x + texelSize.y) * 0.5f;
        const U16 radius = meanTexel > 0.f ? to_U16( std::clamp( std::round( settings._blur / meanTexel ), 0.f, 4096.f ) ) : U16{ 0u };
        BlurField( fields._forest, radius );
        // The blur turns a straight painted edge into a ramp this long, so this much of the ramp is a metre of ground
        const bool pushed = habitat != nullptr && !habitat->empty() && settings._habitatPush > 0.f;
        DIVIDE_ASSERT( !pushed || (habitat->width() == mask.width() && habitat->height() == mask.height()), "A forest's habitat must share its mask's size" );
        const F32 rampPerMetre = meanTexel > 0.f ? 1.f / (to_F32( 2u * radius + 1u ) * meanTexel) : 0.f;

        for ( U16 y = 0u; y < fields._forest.height(); ++y )
        {
            for ( U16 x = 0u; x < fields._forest.width(); ++x )
            {
                const float2 position{ (to_F32( x ) + 0.5f) * texelSize.x, (to_F32( y ) + 0.5f) * texelSize.y };
                F32& forest = fields._forest.at( x, y );
                F32 metres = 0.f;
                if ( settings._wobble > 0.f )
                {
                    const F32 noise = VegetationValueNoise( position / settings._wobbleSize, Config::Vegetation::FOREST_WOBBLE_SALT ) * 2.f - 1.f;
                    metres += noise * settings._wobble;
                }
                if ( pushed )
                {
                    metres += (2.f * habitat->at( x, y ) - 1.f) * settings._habitatPush;
                }
                forest = SmoothRise( FOREST_START, FOREST_WHOLE, forest + std::clamp( metres * rampPerMetre, -FOREST_START, FOREST_START ) );
                if ( settings._clearings > 0.f )
                {
                    const F32 noise = VegetationValueNoise( position / settings._clearingSize, Config::Vegetation::FOREST_CLEARING_SALT );
                    forest *= 1.f - settings._clearings * SmoothRise( CLEARING_EDGE, CLEARING_CORE, noise );
                }
            }
        }

        fields._edge = SignedDistanceField( fields._forest, 0.5f, texelSize );
        return fields;
    }

    ScalarField BuildCanopyField( const U16 width, const U16 height, const float2 texelSize, const std::span<const TreeCrown> crowns )
    {
        // Sample positions inside a texel, per axis: a crown smaller than a texel still covers its share of one
        constexpr std::array<F32, 2> TAPS{ 0.25f, 0.75f };
        constexpr F32 TAP_SHARE = 1.f / to_F32( TAPS.size() * TAPS.size() );
        // The outer share of a crown's radius over which its cover thins out
        constexpr F32 RIM_SHARE = 1.f / 3.f;

        ScalarField canopy( width, height, 0.f );
        if ( width == 0u || height == 0u || texelSize.x <= 0.f || texelSize.y <= 0.f )
        {
            return canopy;
        }

        const auto texelAt = []( const F32 metres, const F32 texel, const U16 count ) noexcept
        {
            return std::clamp( to_I32( std::floor( metres / texel ) ), 0, count - 1 );
        };
        for ( const TreeCrown& crown : crowns )
        {
            if ( !(crown._radius > 0.f) )
            {
                continue;
            }
            const I32 firstX = texelAt( crown._position.x - crown._radius, texelSize.x, width );
            const I32 lastX  = texelAt( crown._position.x + crown._radius, texelSize.x, width );
            const I32 firstY = texelAt( crown._position.y - crown._radius, texelSize.y, height );
            const I32 lastY  = texelAt( crown._position.y + crown._radius, texelSize.y, height );
            const F32 rim = crown._radius * RIM_SHARE;
            for ( I32 y = firstY; y <= lastY; ++y )
            {
                for ( I32 x = firstX; x <= lastX; ++x )
                {
                    F32 cover = 0.f;
                    for ( const F32 tapY : TAPS )
                    {
                        for ( const F32 tapX : TAPS )
                        {
                            const F32 offsetX = (to_F32( x ) + tapX) * texelSize.x - crown._position.x;
                            const F32 offsetY = (to_F32( y ) + tapY) * texelSize.y - crown._position.y;
                            cover += std::clamp( (crown._radius - std::sqrt( offsetX * offsetX + offsetY * offsetY )) / rim, 0.f, 1.f );
                        }
                    }
                    F32& texel = canopy.at( to_U16( x ), to_U16( y ) );
                    texel = std::max( texel, cover * TAP_SHARE );
                }
            }
        }
        return canopy;
    }

    ScalarField BuildSuitabilityMap( const std::span<const PlacementResponse> responses, const PlacementFieldGrids& grids, const U16 width, const U16 height )
    {
        ScalarField suitability( width, height, 1.f );
        const std::span<F32> texels = suitability.texels();
        for ( const PlacementResponse& response : responses )
        {
            const ScalarField* grid = grids[to_base( response._field )];
            if ( grid == nullptr )
            {
                continue;
            }
            const std::span<const F32> values = grid->texels();
            DIVIDE_ASSERT( values.size() == texels.size(), "Placement fields must share the suitability map's size" );
            for ( size_t i = 0u; i < texels.size(); ++i )
            {
                texels[i] *= EvaluatePlacementResponse( response, values[i] );
            }
        }
        return suitability;
    }

    TreePlacementRules TreeRulesByMesh( const VegetationPlacementRules& rules, const size_t meshCount )
    {
        constexpr PlacementResponse FIXED_SLOPE_LIMIT
        {
            ._fullTo    = Config::Vegetation::TREE_SLOPE_LIMIT_DEGREES,
            ._zeroAbove = Config::Vegetation::TREE_SLOPE_LIMIT_DEGREES,
            ._field     = PlacementField::SLOPE
        };

        TreePlacementRules byMesh{};
        for ( size_t mesh = 0u; mesh < std::min( meshCount, to_size( MAX_PLACEMENT_TREE_RULES ) ); ++mesh )
        {
            const auto rule = std::ranges::find( rules._trees, to_U8( mesh ), &TreePlacementRule::_mesh );
            byMesh.push_back( rule != rules._trees.end() ? *rule : TreePlacementRule{ ._mesh = to_U8( mesh ) } );
            if ( byMesh.back()._habitat.empty() )
            {
                byMesh.back()._habitat.push_back( FIXED_SLOPE_LIMIT );
            }
        }
        return byMesh;
    }

    TreeSuitability BuildTreeSuitability( const TreePlacementRules& rulesByMesh, const PlacementFieldGrids& grids, const U16 width, const U16 height )
    {
        TreeSuitability suitability;
        suitability.reserve( rulesByMesh.size() );
        for ( const TreePlacementRule& rule : rulesByMesh )
        {
            suitability.push_back( TreeMeshSuitability
            {
                ._habitat = BuildSuitabilityMap( { rule._habitat.data(), rule._habitat.size() }, grids, width, height ),
                ._size    = BuildSuitabilityMap( { rule._size.data(), rule._size.size() }, grids, width, height )
            } );
        }
        return suitability;
    }

    ScalarField BuildBestHabitat( const TreePlacementRules& rulesByMesh, const std::span<const F32> densities, const PlacementFieldGrids& grids, const U16 width, const U16 height )
    {
        if ( std::ranges::none_of( densities.first( rulesByMesh.size() ), []( const F32 density ) { return density > 0.f; } ) )
        {
            return {};
        }
        ScalarField best( width, height, 0.f );
        for ( size_t mesh = 0u; mesh < rulesByMesh.size(); ++mesh )
        {
            if ( densities[mesh] <= 0.f )
            {
                continue;
            }
            const PlacementResponses& responses = rulesByMesh[mesh]._habitat;
            const ScalarField habitat = BuildSuitabilityMap( { responses.data(), responses.size() }, grids, width, height );
            std::ranges::transform( best.texels(), habitat.texels(), best.texels().begin(), []( const F32 lhs, const F32 rhs ) { return std::max( lhs, rhs ); } );
        }
        return best;
    }

    PlacementFieldGrids VegetationPlacementFields::grids() const noexcept
    {
        PlacementFieldGrids grids = TerrainFieldGrids( _terrain );
        if ( !_rock.empty() )
        {
            grids[to_base( PlacementField::ROCK )] = &_rock;
        }
        if ( !_forest._forest.empty() )
        {
            grids[to_base( PlacementField::FOREST )] = &_forest._forest;
            grids[to_base( PlacementField::EDGE )]   = &_forest._edge;
        }
        return grids;
    }

    GrassSuitability BuildGrassSuitability( const GrassPlacementRules& rules, const PlacementFieldGrids& grids, const U16 width, const U16 height )
    {
        GrassSuitability suitability
        {
            ._density = BuildSuitabilityMap( { rules._density.data(), rules._density.size() }, grids, width, height ),
            ._blades  = BuildSuitabilityMap( { rules._blades.data(), rules._blades.size() }, grids, width, height ),
            ._size    = BuildSuitabilityMap( { rules._size.data(), rules._size.size() }, grids, width, height ),
            ._slots   = {}
        };
        suitability._slots.reserve( rules._slots.size() );
        for ( const GrassSlotRule& rule : rules._slots )
        {
            suitability._slots.push_back( GrassSlotSuitability
            {
                ._map     = BuildSuitabilityMap( { rule._habitat.data(), rule._habitat.size() }, grids, width, height ),
                ._slot    = rule._slot,
                ._clutter = rule._clutter
            } );
        }
        return suitability;
    }

} //namespace Divide
