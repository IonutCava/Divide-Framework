--Compute.Generate

// Copyright (c) 2026 DIVIDE-Studio

/*******************************************************************************
Copyright (C) 2013 John Chapman

This software is distributed freely under the terms of the MIT License.
See "license.txt" or "http://copyfree.org/licenses/mit/license.txt".
*******************************************************************************/
// Reconstruct pixel centres from the invocation ID and sample mip zero explicitly.
#include "utility.cmn"
#include "ssaoResampling.cmn"
#include "unpackNormal.cmn"

#define projectionMatrix PushData0
#define invProjectionMatrix PushData1

uniform vec2 SSAO_NOISE_SCALE;
uniform vec2 _zPlanes;
uniform float SSAO_RADIUS;
uniform float SSAO_BIAS;
uniform float SSAO_INTENSITY;
uniform float maxRange;
uniform float fadeStart;
uniform vec4 sampleKernel[SSAO_SAMPLE_COUNT];
uniform int ssaoDebugView;

DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_0 ) uniform sampler2D texNoise;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_1 ) uniform sampler2D texDepthMap;
#if !defined( COMPUTE_HALF_RES )
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_2 ) uniform sampler2D texNormals;
#else //!COMPUTE_HALF_RES
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_2 ) uniform sampler2D texFullDepthMap;
#endif //!COMPUTE_HALF_RES
DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, r16f ) uniform ACCESS_W image2D _aoOut;

#define SSAO_DEPTH_ULP_MARGIN 16u
#define SSAO_MIN_RADIUS_PX 1.f
#define SSAO_FULL_RADIUS_PX 3.f

layout( local_size_x = SSAO_CS_GROUP_SIZE, local_size_y = SSAO_CS_GROUP_SIZE, local_size_z = 1 ) in;
void main()
{
    const ivec2 outSize = imageSize( _aoOut );
    const ivec2 pixel   = ivec2( gl_GlobalInvocationID.xy );
    if ( any( greaterThanEqual( pixel, outSize ) ) )
    {
        return;
    }

    if ( ssaoDebugView != SSAO_DEBUG_NONE &&
         ssaoDebugView != SSAO_DEBUG_SSAO )
    {
        imageStore( _aoOut, pixel, vec4( 1.f ) );
        return;
    }

    const vec2 texCoord = ( vec2( pixel ) + 0.5f ) / vec2( outSize );

#if defined( COMPUTE_HALF_RES )
    const ivec2 fullSize       = textureSize( texFullDepthMap, 0 );
    const ivec2 halfSize       = textureSize( texDepthMap, 0 );
    const ivec2 halfPixel      = min( pixel, halfSize - 1 );
    const vec4  depthAndNormal = texelFetch( texDepthMap, halfPixel, 0 );
    const int   sampleOffset   = int( depthAndNormal.a );
    const ivec2 offset         = ivec2( sampleOffset & 1, sampleOffset >> 1 );
    const ivec2 sourcePixel    = SSAO_DOWNSAMPLE_SOURCE_PIXEL( halfPixel, offset, fullSize - 1 );
    const vec2  sceneUV        = SSAO_SOURCE_UV( vec2( sourcePixel ), vec2( fullSize ) );
    const float sceneDepth     = depthAndNormal.r;
    const vec2  encodedNormal  = depthAndNormal.gb;
    const float screenHeight   = float( halfSize.y );
#else
    const vec2  sceneUV       = texCoord;
    const float sceneDepth    = texelFetch( texDepthMap, pixel, 0 ).r;
    const vec2  encodedNormal = texelFetch( texNormals, pixel, 0 ).rg;
    const float screenHeight  = float( textureSize( texDepthMap, 0 ).y );
#endif
    const float sceneRange   = _zPlanes.y - _zPlanes.x;
    const float linDepth01   = ToLinearDepth( sceneDepth, _zPlanes ) / sceneRange;
    const vec3  fragPosView  = ViewSpacePos( sceneUV, sceneDepth, invProjectionMatrix );
    const float clipW        = ( projectionMatrix * vec4( fragPosView, 1.f ) ).w;
    const float radiusPx     = SSAO_RADIUS * abs( projectionMatrix[1][1] ) * 0.5f * screenHeight / max( clipW, 1e-5f );
    const float radiusWeight = smoothstep( SSAO_MIN_RADIUS_PX, SSAO_FULL_RADIUS_PX, radiusPx );
    float       result       = 1.f;
    if ( linDepth01 <= maxRange && radiusWeight > 0.f )
    {
        const float depthStep = uintBitsToFloat( floatBitsToUint( sceneDepth ) + SSAO_DEPTH_ULP_MARGIN );
        const float bias      = SSAO_BIAS + abs( ViewSpaceZ( depthStep, invProjectionMatrix ) - ViewSpaceZ( sceneDepth, invProjectionMatrix ) );

        const vec3 normalView    = normalize( unpackNormal( encodedNormal ) );
        const vec3 randomVector  = textureLod( texNoise, texCoord * SSAO_NOISE_SCALE, 0.f ).rgb;
        const vec3 tangentView   = normalize( randomVector - normalView * dot( randomVector, normalView ) );
        const vec3 bitangentView = cross( normalView, tangentView );
        const mat3 kernelMatrix  = mat3( tangentView, bitangentView, normalView );

        float occlusion = 0.f;
        for ( int i = 0; i < SSAO_SAMPLE_COUNT; ++i )
        {
            const vec3 sampleVector   = kernelMatrix * sampleKernel[i].xyz;
            const vec3 samplePosView  = fragPosView + ( sampleVector * SSAO_RADIUS );
            const vec3 samplePointNDC = Homogenize( projectionMatrix * vec4( samplePosView, 1.f ) );
            const vec2 samplePointUV  = samplePointNDC.xy * 0.5f + 0.5f;

#if defined( COMPUTE_HALF_RES )
            const ivec2 samplePixel = clamp( ivec2( SSAO_HALF_SAMPLE_POSITION( samplePointUV, vec2( fullSize ) ) ), ivec2( 0 ), halfSize - 1 );
            const float sampleDepth = ViewSpaceZ( texelFetch( texDepthMap, samplePixel, 0 ).r, invProjectionMatrix );
#else
            const float sampleDepth = ViewSpaceZ( textureLod( texDepthMap, samplePointUV, 0.f ).r, invProjectionMatrix );
#endif
            const float rangeCheck = smoothstep( 0.f, 1.f, SSAO_RADIUS / abs( fragPosView.z - sampleDepth ) );
            occlusion += ( sampleDepth >= samplePosView.z + bias ? 1.f : 0.f ) * rangeCheck;
        }
        const float ao = pow( 1.f - radiusWeight * ( occlusion / SSAO_SAMPLE_COUNT ), SSAO_INTENSITY );
        result = Saturate( ao + smoothstep( fadeStart * maxRange, maxRange, linDepth01 ) );
    }

    imageStore( _aoOut, pixel, vec4( result ) );
}

--Compute.Downsample

// Copyright (c) 2026 DIVIDE-Studio

#include "ssaoResampling.cmn"
#include "ssaoDownsample.cmn"

DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_1 ) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_2 ) uniform sampler2D texNormal;
DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, rgba32f ) uniform ACCESS_W image2D _depthNormalsOut;

layout( local_size_x = SSAO_CS_GROUP_SIZE, local_size_y = SSAO_CS_GROUP_SIZE, local_size_z = 1 ) in;
void main()
{
    const ivec2 targetSize  = imageSize( _depthNormalsOut );
    const ivec2 targetPixel = ivec2( gl_GlobalInvocationID.xy );
    if ( any( greaterThanEqual( targetPixel, targetSize ) ) )
    {
        return;
    }

    const ivec2 offsets[] = ivec2[]( ivec2( 0, 0 ),
                                     ivec2( 0, 1 ),
                                     ivec2( 1, 1 ),
                                     ivec2( 1, 0 ) );
    const ivec2 sourceMax = textureSize( texDepthMap, 0 ) - 1;
    float d[4];
    vec2 pn[4];
    for ( int i = 0; i < 4; ++i )
    {
        const ivec2 sourcePixel = SSAO_DOWNSAMPLE_SOURCE_PIXEL( targetPixel, offsets[i], sourceMax );
        d[i]  = texelFetch( texDepthMap, sourcePixel, 0 ).r;
        pn[i] = texelFetch( texNormal, sourcePixel, 0 ).rg;
    }

    const int i = representativeDepthIndex( vec4( d[0], d[1], d[2], d[3] ) );
    imageStore( _depthNormalsOut, targetPixel, vec4( d[i], pn[i], float( offsets[i].x + offsets[i].y * 2 ) ) );
}

--Compute.Upsample

// Copyright (c) 2026 DIVIDE-Studio

#include "ssaoResampling.cmn"
#include "unpackNormal.cmn"

DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_0 ) uniform sampler2D texSSAOLinear;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_1 ) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_2 ) uniform sampler2D texSSAONormalsDepth;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_3 ) uniform sampler2D texSSAONearest;
DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, r16f ) uniform ACCESS_W image2D _aoOut;

layout( local_size_x = SSAO_CS_GROUP_SIZE, local_size_y = SSAO_CS_GROUP_SIZE, local_size_z = 1 ) in;
void main()
{
    const ivec2 fullSize = imageSize( _aoOut );
    const ivec2 pixel    = ivec2( gl_GlobalInvocationID.xy );
    if ( any( greaterThanEqual( pixel, fullSize ) ) )
    {
        return;
    }

    const vec2  texCoord  = ( vec2( pixel ) + 0.5f ) / vec2( fullSize );
    const ivec2 offsets[] = ivec2[]( ivec2( 0, 0 ),
                                     ivec2( 0, 1 ),
                                     ivec2( 1, 0 ),
                                     ivec2( 1, 1 ) );
    const ivec2 sourceSize   = textureSize( texSSAONormalsDepth, 0 );
    const vec2  halfPosition = SSAO_HALF_GRID_POSITION( texCoord * vec2( fullSize ), vec2( fullSize ), vec2( fullSize & ivec2( 1 ) ) );
    const ivec2 base         = ivec2( floor( halfPosition ) );
    const vec2  halfUV       = SSAO_SOURCE_UV( halfPosition, vec2( sourceSize ) );
    const ivec2 sourceMax    = sourceSize - 1;
    float d[4];
    float ao[4];
    vec3 n[4];
    for ( int i = 0; i < 4; ++i )
    {
        const ivec2 sourcePixel    = SSAO_CLAMP_SOURCE_PIXEL( base, offsets[i], ivec2( 0 ), sourceMax );
        const vec3  depthAndNormal = texelFetch( texSSAONormalsDepth, sourcePixel, 0 ).rgb;
        d[i]  = depthAndNormal.r;
        n[i]  = unpackNormal( depthAndNormal.gb );
        ao[i] = texelFetch( texSSAONearest, sourcePixel, 0 ).r;
    }

    const float d0             = texelFetch( texDepthMap, pixel, 0 ).r;
    int         bestDepthIndex = 0;
    float       minDistance    = abs( d0 - d[0] );
    for ( int i = 1; i < 4; ++i )
    {
        const float dist = abs( d0 - d[i] );
        if ( minDistance > dist )
        {
            minDistance    = dist;
            bestDepthIndex = i;
        }
    }

    const float dot01  = dot( n[0], n[1] );
    const float dot02  = dot( n[0], n[2] );
    const float dot03  = dot( n[0], n[3] );
    const float minDot = min( dot01, min( dot02, dot03 ) );
    const float s      = step( 0.997f, minDot );

    imageStore( _aoOut, pixel, vec4( mix( ao[bestDepthIndex], textureLod( texSSAOLinear, halfUV, 0.f ).r, s ) ) );
}

--Compute.Blur

/* Copyright (c) 2014-2018, NVIDIA CORPORATION. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *  * Neither the name of NVIDIA CORPORATION nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

// SSAOPass.glsl's SSAOBlur.Nvidia horizontal + vertical passes fused into one dispatch.
// Each group loads its tile plus a blurKernelSize apron of linear depth, normal and AO into groupshared
// memory once, runs the horizontal pass for the tile rows and apron rows, rounds that intermediate to
// fp16 like the fragment path's R16F blur buffer, then runs the vertical pass. Out-of-range taps clamp to
// the edge texel, which is what the fragment path's clamp-to-edge sampler at texel centres returns.

#include "utility.cmn"
#include "unpackNormal.cmn"

DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_0 ) uniform sampler2D texSSAO;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_1 ) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_2 ) uniform sampler2D texNormal;
DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, r16f ) uniform ACCESS_W image2D _aoOut;

uniform vec2 _zPlanes;
uniform float depthThreshold;
uniform float blurSharpness;
uniform int blurKernelSize;

#define TILE SSAO_BLUR_TILE
// The apron is the configured blur radius, fixed when the program is built.
#define APRON SSAO_BLUR_RADIUS
#define LDS_DIM ( TILE + 2 * APRON )
#define LDS_COUNT ( LDS_DIM * LDS_DIM )

shared float tileDepth[LDS_COUNT];
shared float tileNormalX[LDS_COUNT];
shared float tileNormalY[LDS_COUNT];
shared float tileNormalZ[LDS_COUNT];
shared float tileAO[LDS_COUNT];
shared float horizontalAO[LDS_DIM * TILE];

// Normals are decoded once per texel on load, not once per tap.
vec3 loadLDSNormal( in int idx )
{
    return vec3( tileNormalX[idx], tileNormalY[idx], tileNormalZ[idx] );
}

float blurWeight( in int r, in float d, in float centerDepth, in vec3 n, in vec3 centerNormal )
{
    const float depthDelta = depthThreshold * _zPlanes.y;
    if ( abs( centerDepth - d ) < depthDelta && dot( centerNormal, n ) > 0.75f )
    {
        const float blurSigma   = blurKernelSize * 0.5f;
        const float blurFalloff = 1.f / ( 2.f * blurSigma * blurSigma );
        const float ddiff       = ( d - centerDepth ) * blurSharpness;
        return exp2( -r * r * blurFalloff - ddiff * ddiff );
    }
    return 0.f;
}

layout( local_size_x = TILE, local_size_y = TILE, local_size_z = 1 ) in;
void main()
{
    const ivec2 size       = imageSize( _aoOut );
    const ivec2 tileOrigin = ivec2( gl_WorkGroupID.xy ) * TILE;
    const int   localIndex = int( gl_LocalInvocationIndex );

    for ( int i = localIndex; i < LDS_COUNT; i += TILE * TILE )
    {
        const ivec2 lds = ivec2( i % LDS_DIM, i / LDS_DIM );
        const ivec2 src = clamp( tileOrigin + lds - APRON, ivec2( 0 ), size - 1 );
        tileDepth[i] = ToLinearDepth( texelFetch( texDepthMap, src, 0 ).r, _zPlanes );
        // normalize() again, as the fragment blur does on top of unpackNormal's own.
        const vec3 n = normalize( unpackNormal( texelFetch( texNormal, src, 0 ).rg ) );
        tileNormalX[i] = n.x;
        tileNormalY[i] = n.y;
        tileNormalZ[i] = n.z;
        tileAO[i]      = texelFetch( texSSAO, src, 0 ).r;
    }
    barrier();

    // Horizontal pass: every tile column, for the tile rows plus the vertical apron.
    for ( int i = localIndex; i < LDS_DIM * TILE; i += TILE * TILE )
    {
        const int   x            = i % TILE + APRON;
        const int   y            = i / TILE;
        const int   c            = y * LDS_DIM + x;
        const float centerDepth  = tileDepth[c];
        const vec3  centerNormal = loadLDSNormal( c );
        float       aoSum        = tileAO[c];
        float       weightSum    = 1.f;
        // Same summation order as the fragment pass: +1..+R, then -1..-R.
        for ( int s = 1; s >= -1; s -= 2 )
        {
            for ( int r = 1; r <= APRON; ++r )
            {
                const int   t = c + s * r;
                const float w = blurWeight( r, tileDepth[t], centerDepth, loadLDSNormal( t ), centerNormal );
                aoSum     += tileAO[t] * w;
                weightSum += w;
            }
        }
        // The fragment path stores this intermediate in an R16F target.
        horizontalAO[i] = unpackHalf2x16( packHalf2x16( vec2( aoSum / weightSum, 0.f ) ) ).x;
    }
    barrier();

    const ivec2 pixel = tileOrigin + ivec2( gl_LocalInvocationID.xy );
    if ( any( greaterThanEqual( pixel, size ) ) )
    {
        return;
    }

    const int   lx           = int( gl_LocalInvocationID.x );
    const int   ly           = int( gl_LocalInvocationID.y ) + APRON;
    const int   c            = ly * LDS_DIM + lx + APRON;
    const float centerDepth  = tileDepth[c];
    const vec3  centerNormal = loadLDSNormal( c );
    float       aoSum        = horizontalAO[ly * TILE + lx];
    float       weightSum    = 1.f;
    for ( int s = 1; s >= -1; s -= 2 )
    {
        for ( int r = 1; r <= APRON; ++r )
        {
            const int   y = ly + s * r;
            const int   t = y * LDS_DIM + lx + APRON;
            const float w = blurWeight( r, tileDepth[t], centerDepth, loadLDSNormal( t ), centerNormal );
            aoSum     += horizontalAO[y * TILE + lx] * w;
            weightSum += w;
        }
    }

    imageStore( _aoOut, pixel, vec4( aoSum / weightSum ) );
}

--Compute.Copy

// Copyright (c) 2026 DIVIDE-Studio

DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_0 ) uniform sampler2D texSSAO;
DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, r16f ) uniform ACCESS_W image2D _aoOut;

layout( local_size_x = SSAO_CS_GROUP_SIZE, local_size_y = SSAO_CS_GROUP_SIZE, local_size_z = 1 ) in;
void main()
{
    const ivec2 pixel = ivec2( gl_GlobalInvocationID.xy );
    if ( all( lessThan( pixel, imageSize( _aoOut ) ) ) )
    {
        imageStore( _aoOut, pixel, vec4( texelFetch( texSSAO, pixel, 0 ).r ) );
    }
}
