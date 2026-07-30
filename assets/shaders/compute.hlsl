// A simple shader that multiplies each element by 2
RWStructuredBuffer<float> DataBuffer : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    DataBuffer[DTid.x] *= 2.0f;
}