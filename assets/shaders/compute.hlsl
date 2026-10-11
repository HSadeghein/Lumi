// A simple shader that multiplies each element by 2
#include "shader_shared.h"

LUMI_COMPUTE_RW_BUFFER(float, DataBuffer, 0);

[numthreads(64, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID)
{
    DataBuffer[DTid.x] *= 2.0f;
}
