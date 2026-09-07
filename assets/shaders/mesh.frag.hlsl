// Hemisphere ambient plus one fixed directional light, matching the direction
// the box shader's hand-picked per-face brightnesses imply: the scene reads the
// same whether a shape came from a box or from a mesh.
struct Input
{
    float4 Color : TEXCOORD0;
    float3 Normal : TEXCOORD1;
};

float4 main(Input input) : SV_Target0
{
    float3 normal = normalize(input.Normal);
    float3 light_direction = normalize(float3(-0.3f, 0.9f, -0.35f));
    // abs() rather than saturate(): the pipeline does not cull, so a face seen
    // from behind should still be lit rather than falling to pure ambient.
    float diffuse = abs(dot(normal, light_direction));
    float brightness = 0.4f + 0.6f * diffuse;
    return float4(input.Color.rgb * brightness, input.Color.a);
}
