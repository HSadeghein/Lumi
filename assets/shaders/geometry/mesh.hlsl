// Mesh pipeline, for loaded meshes and boxes.
//
// Vertex stage: slot 0 holds the per-frame camera; per-draw object constants
// live in a storage buffer instead of a second uniform buffer, one entry per
// indirect draw command, indexed by DrawID — an instance-rate attribute rather
// than SV_InstanceID, since SV_InstanceID's relationship to a draw's
// first_instance is not consistent across backends while instance-rate vertex
// fetch is.
//
// Fragment stage: writes the surface into the G-buffer rather than shading it.
// Target order and formats match gbuffer.hpp; lighting happens later, in a
// pass that reads these targets back.
//
// The headers are the ones the C++ side compiles, staged next to the
// executable as the shader include directory.
#include "camera_constants.h"
#include "gbuffer_layout.h"
#include "material_ids.h"
#include "object_constants.h"
#include "pixel_art.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);
LUMI_STRUCTURED_BUFFER(object_constants, Objects, 0);

LUMI_FRAGMENT_CONSTANT_BUFFER(pixel_art_constants, PixelArt, 0);

struct VertexInput
{
    float3 Position : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    // Unread, but declared: locations follow declaration order, so it keeps
    // Color and DrawID on the locations mesh_vertex_input gives them.
    float2 UV : TEXCOORD2;
    float4 Color : TEXCOORD3;
    uint DrawID : TEXCOORD4;
};

struct VertexOutput
{
    // Every field here except Position must be read by fragment_main. The
    // fragment stage's unused inputs are dropped on the way to DXIL, which
    // shifts the rest onto registers the vertex stage does not write, and
    // D3D12 then refuses the pipeline. Position is last, so dropping it shifts
    // nothing.
    float4 Color : TEXCOORD0;
    float3 Emissive : TEXCOORD1;
    nointerpolation uint MaterialID : TEXCOORD2;
    float3 Normal : TEXCOORD3;
    float3 World : TEXCOORD4;
    nointerpolation float3 BoundsMin : TEXCOORD5;
    nointerpolation float3 BoundsMax : TEXCOORD6;
    float4 Position : SV_Position;
};

VertexOutput vertex_main(VertexInput input)
{
    object_constants object = Objects[input.DrawID];

    VertexOutput output;
    float4 world = mul(object.model, float4(input.Position, 1.0f));
    output.Position = mul(Camera.view_projection, world);
    output.Color = input.Color * object.base_color;
    output.Emissive = object.emissive.rgb;
    output.MaterialID = object.material_id;
    // The model matrix only ever scales and translates here, so the inverse
    // transpose reduces to dividing each axis by its scale.
    output.Normal = normalize(input.Normal * object.normal_scale.xyz);
    output.World = world.xyz;
    output.BoundsMin = object.bounds_min.xyz;
    output.BoundsMax = object.bounds_max.xyz;
    return output;
}

// The pixel-art surface: every art pixel gets its own slight shade, and the
// outermost pixels of each face form a rim - lit along the face's top edge
// (the front edge, for a floor), dark along the rest - the way pixel art
// outlines a block.
float3 pixel_art_albedo(float3 color, VertexOutput input)
{
    float3 px = pixel_cell_size(PixelArt);
    float3 normal = normalize(input.Normal);

    // Half a pixel into the box, so a point on a face lands in the cell inside
    // it rather than flickering between the two cells the face's plane splits.
    float3 cell = pixel_cell(input.World - normal * (px * 0.5f), px);
    float shade = 1.0f + (cell_hash(cell) - 0.5f) * 2.0f * PixelArt.texture_noise;

    // First and last cell of the box along the face's two axes. The second
    // axis is y on walls and z (towards the camera) on floors, so its last
    // cell is the lit edge either way.
    float2 at = face_axes(cell, normal);
    float2 first = face_axes(pixel_cell(input.BoundsMin + px * 0.5f, px), normal);
    float2 last = face_axes(pixel_cell(input.BoundsMax - px * 0.5f, px), normal);
    if (at.y >= last.y)
        shade += PixelArt.edge_strength;
    else if (at.y <= first.y || at.x <= first.x || at.x >= last.x)
        shade -= PixelArt.edge_strength;

    return saturate(color * shade);
}

GBufferOutput fragment_main(VertexOutput input)
{
    float3 albedo = input.MaterialID == MATERIAL_ID_PIXEL_ART
                        ? pixel_art_albedo(input.Color.rgb, input)
                        : input.Color.rgb;

    GBufferOutput output;
    output.Albedo = float4(albedo, 1.0f);
    output.Emissive = float4(input.Emissive, 0.0f);
    output.MaterialID = encode_material_id(input.MaterialID);
    output.Normal = encode_normal(input.Normal);
    return output;
}
