-- Fragment

layout(location = 0) out vec4 _colourOut;

void main()
{
    const uvec2 cell = uvec2( gl_FragCoord.xy / cellSize );
    _colourOut = vec4( vec3( ( ( cell.x + cell.y ) & 1u ) == 0u ? 0.55f : 0.35f ), 1.f );
}
