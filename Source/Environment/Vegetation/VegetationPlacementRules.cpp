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

            const std::optional<F32> zeroBelow = ReadBound( node, "zeroBelow" );
            const std::optional<F32> fullFrom  = ReadBound( node, "fullFrom" );
            const std::optional<F32> fullTo    = ReadBound( node, "fullTo" );
            const std::optional<F32> zeroAbove = ReadBound( node, "zeroAbove" );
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

        void HashValue( U64& hashInOut, const F32 value ) noexcept
        {
            hashInOut = (hashInOut ^ std::bit_cast<U32>( value )) * prime_64_const;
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

        TerrainFieldSettings& fields = rules._fields;
        fields._smoothing = read( placement, "smoothing", fields._smoothing, TerrainFieldSettings::MIN_SMOOTHING, TerrainFieldSettings::MAX_SMOOTHING );
        if ( const XML::Node water = placement.child( "water" ) )
        {
            fields._hasWater   = true;
            fields._waterLevel = read( water, "level", fields._waterLevel, F32_LOWEST, F32_MAX );
            fields._waterReach = read( water, "reach", fields._waterReach, TerrainFieldSettings::MIN_WATER_FADE, F32_MAX );
            fields._waterRise  = read( water, "rise", fields._waterRise, TerrainFieldSettings::MIN_WATER_FADE, F32_MAX );
        }

        if ( const XML::Node grass = placement.child( "grass" ) )
        {
            rules._grass._sizeMin = read( grass, "sizeMin", rules._grass._sizeMin, GrassPlacementRules::MIN_SIZE, 1.f );
            ReadResponses( grass, "density", rules._grass._density, source );
            ReadResponses( grass, "size", rules._grass._size, source );
        }
        return rules;
    }

    U64 HashGrassPlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept
    {
        hash = _ID( "grass-placement-rules-v1", hash );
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
