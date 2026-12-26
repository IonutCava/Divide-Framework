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
            "water"
        };

        /// What each element of `<placement>` may hold. A reader that looks names up one by one cannot see a
        /// misspelt one, so each element is checked against these.
        constexpr std::array<std::string_view, 1u> PLACEMENT_ATTRIBUTES{ "smoothing" };
        constexpr std::array<std::string_view, 3u> PLACEMENT_CHILDREN{ "water", "exclusion", "grass" };
        constexpr std::array<std::string_view, 5u> EXCLUSION_ATTRIBUTES{ "channelMask", "threshold", "trunkClearance", "trees", "grass" };
        constexpr std::array<std::string_view, 3u> WATER_ATTRIBUTES{ "level", "reach", "rise" };
        constexpr std::array<std::string_view, 1u> GRASS_ATTRIBUTES{ "sizeMin" };
        constexpr std::array<std::string_view, 2u> GRASS_CHILDREN{ "density", "size" };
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

        [[nodiscard]] std::optional<PlacementResponse> ReadResponse( const XML::Node& node, const std::string_view source )
        {
            const std::string_view fieldName = node.attribute( "field" ).value_or( "" );
            PlacementResponse response{};
            response._field = PlacementFieldFromName( fieldName );
            if ( response._field == PlacementField::COUNT )
            {
                Console::warnfn( "Vegetation placement in {} has a <{}> response to [ {} ], which no field is called. Ignoring the response.", source, node.name(), fieldName );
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

        void ReadResponses( const XML::Node& ruleNode, const char* kind, PlacementResponses& responsesOut, const std::string_view source )
        {
            for ( const XML::Node node : ruleNode.children( kind ) )
            {
                if ( responsesOut.size() == MAX_PLACEMENT_RESPONSES )
                {
                    Console::warnfn( "Vegetation placement in {} lists more than {} <{}> responses for one rule. Ignoring the rest.", source, MAX_PLACEMENT_RESPONSES, kind );
                    return;
                }
                if ( const std::optional<PlacementResponse> response = ReadResponse( node, source ) )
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

                const F32 channelMask = ReadVegetationTuning( node.attribute( "channelMask" ), "channelMask", to_F32( exclusion._channelMask ) );
                if ( channelMask < 1.f || channelMask > 15.f || channelMask != std::floor( channelMask ) )
                {
                    Console::warnfn( "Vegetation placement in {} has an <exclusion> [ {} ] whose channelMask selects no channel: it must be an RGBA bit mask from 1 to 15. Ignoring it.", source, exclusion._file );
                    continue;
                }
                exclusion._channelMask = to_U8( channelMask );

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
            const F32 value = ReadVegetationTuning( node.attribute( name ), name, fallback );
            return ClampVegetationTuning( name, value, fallback, minValue, maxValue, source );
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

        if ( const XML::Node grass = ReadOnlyChild( placement, "grass", source ) )
        {
            WarnAboutUnknownNames( grass, GRASS_ATTRIBUTES, GRASS_CHILDREN, source );
            rules._grass._sizeMin = read( grass, "sizeMin", rules._grass._sizeMin, GrassPlacementRules::MIN_SIZE, 1.f );
            ReadResponses( grass, "density", rules._grass._density, source );
            ReadResponses( grass, "size", rules._grass._size, source );
        }
        return rules;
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
        return hash;
    }

    U64 HashTreePlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept
    {
        hash = _ID( "tree-placement-rules-v1", hash );
        hash = (hash ^ (rules._fields._hasWater ? 1u : 0u)) * prime_64_const;
        if ( rules._fields._hasWater )
        {
            HashValue( hash, rules._fields._waterLevel );
        }
        HashExclusions( hash, rules._exclusions, true );
        return hash;
    }

    ScalarField BuildSuitabilityMap( const std::span<const PlacementResponse> responses, const TerrainFields& fields )
    {
        const ScalarField& heights = fields[TerrainField::HEIGHT];
        ScalarField suitability( heights.width(), heights.height(), 1.f );
        const std::span<F32> texels = suitability.texels();
        for ( const PlacementResponse& response : responses )
        {
            const std::span<const F32> values = fields[PlacementTerrainField( response._field )].texels();
            for ( size_t i = 0u; i < texels.size(); ++i )
            {
                texels[i] *= EvaluatePlacementResponse( response, values[i] );
            }
        }
        return suitability;
    }

    GrassSuitability BuildGrassSuitability( const GrassPlacementRules& rules, const TerrainFields& fields )
    {
        return GrassSuitability
        {
            ._density = BuildSuitabilityMap( { rules._density.data(), rules._density.size() }, fields ),
            ._size    = BuildSuitabilityMap( { rules._size.data(), rules._size.size() }, fields )
        };
    }

} //namespace Divide
