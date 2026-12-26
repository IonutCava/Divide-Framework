// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GroundDecals.h"

#include "Environment/Vegetation/Headers/VegetationPlacement.h"

#include <ranges>

namespace Divide
{

namespace
{
    constexpr std::array<std::string_view, 2>  RULE_NAMES{ "plants", "edge" };
    constexpr std::array<std::string_view, 1>  STYLE_NAMES{ "decal" };
    constexpr std::array<std::string_view, 1>  PLANTS_ATTRIBUTES{ "meshes" };
    constexpr std::array<std::string_view, 3>  EDGE_ATTRIBUTES{ "map", "channelMask", "threshold" };
    constexpr std::array<std::string_view, 12> STYLE_ATTRIBUTES
    {
        "name", "share", "sizeMin", "sizeMax", "aspect", "offsetMin", "offsetMax",
        "brightnessMin", "brightnessMax", "depth", "spacing", "alongEdge"
    };

    void WarnAboutUnknownNames( const XML::Node& node,
                                const std::span<const std::string_view> attributes,
                                const std::span<const std::string_view> children,
                                const std::string_view source )
    {
        for ( const std::string_view attribute : node.unknownAttributes( attributes ) )
        {
            Console::warnfn( "Ground decals in {} have a <{}> with an attribute [ {} ] that nothing reads. Ignoring it.",
                             source, node.name(), attribute );
        }
        for ( const XML::Node child : node.unknownChildren( children ) )
        {
            Console::warnfn( "Ground decals in {} have a <{}> with a child <{}> that nothing reads. Ignoring it.",
                             source, node.name(), child.name() );
        }
    }

    /// Reads the numbers of one element and logs those out of range against its source
    class NumberReader
    {
    public:
        NumberReader( const XML::Node& node, const std::string_view source ) noexcept
            : _node( node )
            , _source( source )
        {
        }

        [[nodiscard]] F32 operator()( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue ) const
        {
            return ClampVegetationTuning( name,                                                           //name
                                          ReadVegetationTuning( _node.attribute( name ), name, fallback ), //value
                                          fallback,                                                       //fallback
                                          minValue,                                                       //minValue
                                          maxValue,                                                       //maxValue
                                          _source );                                                      //source
        }

    private:
        const XML::Node& _node;
        std::string_view _source;
    };

    [[nodiscard]] vector<GroundDecalStyle> ReadStyles( const XML::Node& rule, const std::string_view source )
    {
        constexpr F32 MAX_SIZE = GroundDecalRules::MAX_SIZE;

        vector<GroundDecalStyle> styles;
        for ( const XML::Node node : rule.children( "decal" ) )
        {
            WarnAboutUnknownNames( node, STYLE_ATTRIBUTES, {}, source );
            GroundDecalStyle style{};
            style._definition = Str<64>{ node.attribute( "name" ).value_or( "" ) };
            if ( style._definition.empty() )
            {
                Console::warnfn( "Ground decals in {} have a <decal> without a name. Ignoring it.", source );
                continue;
            }
            const NumberReader read{ node, source };
            style._size._min       = read( "sizeMin", style._size._min, 0.05f, MAX_SIZE );
            style._size._max       = read( "sizeMax", style._size._min, style._size._min, MAX_SIZE );
            style._offset._min     = read( "offsetMin", style._offset._min, -MAX_SIZE, MAX_SIZE );
            style._offset._max     = read( "offsetMax", style._offset._min, style._offset._min, MAX_SIZE );
            style._brightness._min = read( "brightnessMin", style._brightness._min, 0.f, 4.f );
            style._brightness._max = read( "brightnessMax", style._brightness._min, style._brightness._min, 4.f );
            style._aspect          = read( "aspect", style._aspect, 0.05f, std::min( 20.f, MAX_SIZE / style._size._max ) );
            style._depth           = read( "depth", style._depth, 0.05f, MAX_SIZE );
            style._share           = read( "share", style._share, 0.f, 1.f );
            style._spacing         = read( "spacing", style._spacing, GroundDecalRules::MIN_SPACING, F32_MAX );
            style._alongEdge       = node.attribute( "alongEdge", style._alongEdge );
            styles.push_back( style );
        }
        if ( styles.empty() )
        {
            Console::warnfn( "Ground decals in {} have a <{}> without a usable <decal>. Ignoring it.", source, rule.name() );
        }
        return styles;
    }

    /// A bit for each treeMesh the text numbers from one
    [[nodiscard]] U32 ReadMeshMask( const std::string_view text, const std::string_view source )
    {
        U32 mask = 0u;
        for ( const auto word : std::views::split( text, ' ' ) )
        {
            const std::string_view number{ word.begin(), word.end() };
            U32 mesh = 0u;
            if ( number.empty() )
            {
                continue;
            }
            if ( !XML::ParseValue( number, mesh ) || mesh == 0u || mesh > MAX_VEGETATION_TREE_MESHES )
            {
                Console::warnfn( "Ground decals in {} name a plant mesh [ {} ], which is not a number from 1 to {}. Ignoring it.",
                                 source, number, MAX_VEGETATION_TREE_MESHES );
                continue;
            }
            mask |= 1u << (mesh - 1u);
        }
        if ( mask == 0u )
        {
            Console::warnfn( "Ground decals in {} have a <plants> that names no plant mesh. Ignoring it.", source );
        }
        return mask;
    }

    [[nodiscard]] F32 Draw( VegetationPlacementRandom& randomInOut, const GroundDecalRange& range ) noexcept
    {
        return range._min + (range._max - range._min) * randomInOut.unit();
    }

    [[nodiscard]] VegetationPlacementRandom PositionRandom( const float2 position, const U32 rule, const size_t style ) noexcept
    {
        const U64 bits = (to_U64( std::bit_cast<U32>( position.x ) ) << 32u) | std::bit_cast<U32>( position.y );
        return VegetationPointRandom( bits, (rule << 16u) | to_U32( style ) );
    }

    /// The turn that lays a decal's first side along direction on level ground
    [[nodiscard]] Angle::RADIANS_F SpinAlong( const float2 direction ) noexcept
    {
        return Angle::RADIANS_F{ std::atan2( -direction.y, direction.x ) };
    }
}

GroundDecalRules ReadGroundDecals( const XML::Node& descTree, const std::string_view source )
{
    GroundDecalRules rules{};
    const XML::Node node = descTree.child( "groundDecals" );
    WarnAboutUnknownNames( node, {}, RULE_NAMES, source );

    for ( const XML::Node plantsNode : node.children( "plants" ) )
    {
        WarnAboutUnknownNames( plantsNode, PLANTS_ATTRIBUTES, STYLE_NAMES, source );
        GroundDecalPlants plants{};
        plants._meshMask = ReadMeshMask( plantsNode.attribute( "meshes" ).value_or( "" ), source );
        plants._styles   = ReadStyles( plantsNode, source );
        if ( plants._meshMask != 0u && !plants._styles.empty() )
        {
            rules._plants.push_back( MOV( plants ) );
        }
    }
    for ( const XML::Node edgeNode : node.children( "edge" ) )
    {
        WarnAboutUnknownNames( edgeNode, EDGE_ATTRIBUTES, STYLE_NAMES, source );
        const NumberReader read{ edgeNode, source };
        GroundDecalEdge edge{};
        edge._file        = string{ edgeNode.attribute( "map" ).value_or( "" ) };
        edge._threshold   = read( "threshold", edge._threshold, 1.f / 255.f, 1.f );
        edge._channelMask = to_U8( read( "channelMask", to_F32( edge._channelMask ), 1.f, 15.f ) );
        edge._styles      = ReadStyles( edgeNode, source );
        if ( edge._file.empty() )
        {
            Console::warnfn( "Ground decals in {} have an <edge> that names no map. Ignoring it.", source );
        }
        else if ( !edge._styles.empty() )
        {
            rules._edges.push_back( MOV( edge ) );
        }
    }
    return rules;
}

U32 MissingPlantMeshes( const GroundDecalRules& rules, const std::span<const U8> numbers ) noexcept
{
    U32 missing = 0u;
    for ( const GroundDecalPlants& plants : rules._plants )
    {
        missing |= plants._meshMask;
    }
    for ( const U8 number : numbers )
    {
        missing &= ~(1u << number);
    }
    return missing;
}

bool GroundPaint::at( const I32 x, const I32 y ) const noexcept
{
    const size_t column = to_size( std::clamp( x, 0, _width - 1 ) );
    const size_t row    = to_size( std::clamp( y, 0, _height - 1 ) );
    return _texels[row * _width + column] != 0u;
}

vector<GroundEdgePoint> TraceGroundEdge( const GroundPaint& paint )
{
    constexpr I32 REACH = 3;

    vector<GroundEdgePoint> edge;
    const auto addCrossing = [&paint, &edge]( const float2 texel )
    {
        // The paint around the crossing is centred away from the bare side
        float2 towardsPaint{ 0.f, 0.f };
        const I32 column = to_I32( texel.x );
        const I32 row    = to_I32( texel.y );
        for ( I32 y = row - REACH; y <= row + REACH; ++y )
        {
            for ( I32 x = column - REACH; x <= column + REACH; ++x )
            {
                const float2 offset{ x + 0.5f - texel.x, y + 0.5f - texel.y };
                if ( offset.length() <= REACH )
                {
                    towardsPaint += paint.at( x, y ) ? offset : -offset;
                }
            }
        }
        towardsPaint = towardsPaint * paint._texelSize;
        if ( towardsPaint.length() > EPSILON_F32 )
        {
            edge.push_back( GroundEdgePoint
            {
                ._position = paint._origin + texel * paint._texelSize,
                ._outward  = Normalized( -towardsPaint )
            } );
        }
    };

    for ( I32 y = 0; y < paint._height; ++y )
    {
        for ( I32 x = 0; x < paint._width; ++x )
        {
            if ( paint.at( x, y ) != paint.at( x + 1, y ) )
            {
                addCrossing( float2{ x + 1.f, y + 0.5f } );
            }
        }
        for ( I32 x = 0; x < paint._width; ++x )
        {
            if ( paint.at( x, y ) != paint.at( x, y + 1 ) )
            {
                addCrossing( float2{ x + 0.5f, y + 1.f } );
            }
        }
    }
    return edge;
}

void GroundDecals::addPlants( const GroundDecalPlants& rule,
                              const std::span<const PlantFoot> plants,
                              const GroundAt& groundAt )
{
    const U32 ruleIndex = _ruleCount++;
    for ( const PlantFoot& plant : plants )
    {
        if ( ((rule._meshMask >> plant._mesh) & 1u) == 0u )
        {
            continue;
        }
        const float2 foot = plant._position.xz();
        for ( size_t i = 0u; i < rule._styles.size(); ++i )
        {
            const GroundDecalStyle& style = rule._styles[i];
            VegetationPlacementRandom random = PositionRandom( foot, ruleIndex, i );
            if ( random.unit() >= style._share )
            {
                continue;
            }
            const F32 bearing    = random.unit() * M_PI_MUL_2_f;
            const F32 distance   = Draw( random, style._offset ) * plant._growth;
            const F32 width      = Draw( random, style._size ) * plant._growth;
            const F32 brightness = Draw( random, style._brightness );
            const Angle::RADIANS_F spin{ random.unit() * M_PI_MUL_2_f };
            const float2 position = foot + float2{ std::cos( bearing ), std::sin( bearing ) } * distance;
            lay( style,      //style
                 position,   //position
                 width,      //width
                 spin,       //spin
                 brightness, //brightness
                 groundAt ); //groundAt
        }
    }
}

void GroundDecals::addEdge( const GroundDecalEdge& rule,
                            const std::span<const GroundEdgePoint> edge,
                            const GroundAt& groundAt )
{
    // Uneven gaps keep a row of decals from reading as a pattern
    constexpr F32 SHORTEST_GAP = 0.6f;
    constexpr F32 LONGEST_GAP  = 1.4f;

    const U32 ruleIndex = _ruleCount++;
    vector<float2> sites;
    for ( size_t i = 0u; i < rule._styles.size(); ++i )
    {
        const GroundDecalStyle& style = rule._styles[i];
        const F32 longestGap = style._spacing * LONGEST_GAP;
        sites.clear();
        for ( const GroundEdgePoint& point : edge )
        {
            VegetationPlacementRandom random = PositionRandom( point._position, ruleIndex, i );
            const F32 gap = style._spacing * (SHORTEST_GAP + (LONGEST_GAP - SHORTEST_GAP) * random.unit());
            bool crowded = false;
            // The edge runs row by row, so sites further back than the longest gap cannot crowd this one
            for ( auto site = sites.rbegin(); site != sites.rend() && !crowded; ++site )
            {
                if ( point._position.y - site->y > longestGap )
                {
                    break;
                }
                crowded = site->distance( point._position ) < gap;
            }
            if ( crowded )
            {
                continue;
            }
            sites.push_back( point._position );
            if ( random.unit() >= style._share )
            {
                continue;
            }
            const F32 offset     = Draw( random, style._offset );
            const F32 width      = Draw( random, style._size );
            const F32 brightness = Draw( random, style._brightness );
            const F32 turn       = random.unit();
            const float2 along   = float2{ -point._outward.y, point._outward.x } * (turn < 0.5f ? 1.f : -1.f);
            const Angle::RADIANS_F spin = style._alongEdge ? SpinAlong( along ) : Angle::RADIANS_F{ turn * M_PI_MUL_2_f };
            lay( style,                                      //style
                 point._position + point._outward * offset, //position
                 width,                                      //width
                 spin,                                       //spin
                 brightness,                                 //brightness
                 groundAt );                                 //groundAt
        }
    }
}

U16 GroundDecals::definitionIndex( const Str<64>& name )
{
    const auto it = std::ranges::find( _definitions, name );
    const U16 index = to_U16( it - _definitions.begin() );
    if ( it == _definitions.end() )
    {
        _definitions.push_back( name );
    }
    return index;
}

void GroundDecals::lay( const GroundDecalStyle& style,
                        const float2 position,
                        const F32 width,
                        const Angle::RADIANS_F spin,
                        const F32 brightness,
                        const GroundAt& groundAt )
{
    const std::optional<Ground> ground = groundAt( position );
    if ( !ground || ground->_normal.y < Config::Terrain::GROUND_DECAL_MIN_NORMAL_Y )
    {
        return;
    }
    _decals.push_back( Decals::ScatteredDecal
    {
        ._position   = ground->_position,
        ._normal     = ground->_normal,
        ._size       = float3{ width, width * style._aspect, style._depth },
        ._spin       = spin,
        ._brightness = brightness,
        ._definition = definitionIndex( style._definition )
    } );
}

} // namespace Divide
