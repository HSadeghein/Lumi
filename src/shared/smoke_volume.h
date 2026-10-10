#ifndef LUMI_SMOKE_VOLUME_H
#define LUMI_SMOKE_VOLUME_H

// HLSL only: reading the volumetric smoke from outside it - composite (smoke
// shadows and sky occlusion on surfaces) and the particle draws (particles
// seen through smoke, shaded by it). See docs/volumetric_smoke.md, sections
// 7 and 8. Every function returns "no smoke" outside the domain or when
// origin.w is 0, so callers need no branch of their own.
#ifndef __cplusplus

// Where world point p falls in the domain, 0..1 per axis inside it.
float3 smoke_volume_uvw(float4 origin, float4 inv_extent, float3 p)
{
    return (p - origin.xyz) * inv_extent.xyz;
}

bool smoke_volume_inside(float4 origin, float3 uvw)
{
    return origin.w > 0.0f && all(uvw > 0.0f) && all(uvw < 1.0f);
}

// The smoke's light environment at p (smoke_light_env.hlsl): x = smoke
// transmittance towards the sun, y = sky visibility, z = ground visibility,
// w = the scene's sun shadow. Open air (1, 1, 1, 1) outside the smoke.
float4 smoke_volume_environment(float4 origin, float4 inv_extent,
                                Texture3D<float4> environment,
                                SamplerState volume_sampler, float3 p)
{
    float3 uvw = smoke_volume_uvw(origin, inv_extent, p);
    if (!smoke_volume_inside(origin, uvw))
        return float4(1.0f, 1.0f, 1.0f, 1.0f);
    return environment.SampleLevel(volume_sampler, uvw, 0.0f);
}

// How much of the light reaching p from the camera's side gets through the
// smoke between them: 16 steps from p to where the ray towards the camera
// leaves the domain. `to_camera` is a unit vector.
float smoke_volume_view_transmittance(float4 origin, float4 inv_extent,
                                      float             extinction,
                                      Texture3D<float4> medium,
                                      SamplerState volume_sampler, float3 p,
                                      float3 to_camera)
{
    if (origin.w <= 0.0f)
        return 1.0f;
    float3 extent = 1.0f / inv_extent.xyz;
    float3 lo     = origin.xyz;
    float3 hi     = origin.xyz + extent;
    // Where the ray leaves the domain's box, from inside or entering it.
    // Nudged off zero, keeping the sign, so no axis divides by zero.
    float3 inv_dir =
        1.0f / (to_camera + 1e-6f * (step(0.0f, to_camera) * 2.0f - 1.0f));
    float3 t0    = (lo - p) * inv_dir;
    float3 t1    = (hi - p) * inv_dir;
    float  t_in  = max(max(min(t0.x, t1.x), min(t0.y, t1.y)), min(t0.z, t1.z));
    float  t_out = min(min(max(t0.x, t1.x), max(t0.y, t1.y)), max(t0.z, t1.z));
    t_in         = max(t_in, 0.0f);
    if (t_out <= t_in)
        return 1.0f;

    static const uint STEPS       = 16u;
    float             step_length = (t_out - t_in) / float(STEPS);
    float             depth       = 0.0f;
    for (uint i = 0u; i < STEPS; ++i) {
        float3 q = p + to_camera * (t_in + (float(i) + 0.5f) * step_length);
        depth += medium
                     .SampleLevel(volume_sampler,
                                  smoke_volume_uvw(origin, inv_extent, q), 0.0f)
                     .x;
    }
    return exp(-depth * extinction * step_length);
}

#endif

#endif  // LUMI_SMOKE_VOLUME_H
