// One exact texel read per destination pixel. DXGI supplies an unrotated
// source even when the output's physical desktop coordinates are rotated.
Texture2D<float4> source : register(t0);
cbuffer Orientation : register(b0) { int2 axisX; int2 axisY; int2 origin; int2 pad; };
float4 VS(uint i : SV_VertexID) : SV_POSITION {
    return float4(i==1 ? 3 : -1, i==2 ? -3 : 1, 0, 1);
}
float4 PS(float4 pos : SV_POSITION) : SV_TARGET {
    int2 dst=int2(pos.xy);
    return source.Load(int3(origin+dst.x*axisX+dst.y*axisY,0));
}
