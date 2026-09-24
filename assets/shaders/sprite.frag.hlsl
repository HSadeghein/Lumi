// Fragment stage for sprites. Pixel art has hard-edged alpha, so transparent
// texels are discarded rather than blended: the pipeline can then depth-test
// and depth-write like any opaque geometry, and sprites never need sorting.
// Fragment samplers live in space2 under SDL_GPU, texture and sampler sharing
// the slot index passed to bind_fragment_samplers.
Texture2D<float4> SpriteTexture : register(t0, space2);
SamplerState SpriteSampler : register(s0, space2);

struct Input
{
    float2 UV : TEXCOORD0;
    float4 Tint : TEXCOORD1;
};

float4 main(Input input) : SV_Target0
{
    float4 color = SpriteTexture.Sample(SpriteSampler, input.UV) * input.Tint;
    if (color.a < 0.5f)
        discard;
    return float4(color.rgb, 1.0f);
}
