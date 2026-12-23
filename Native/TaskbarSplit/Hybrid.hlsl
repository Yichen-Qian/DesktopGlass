Texture2D<float4> liveStrip : register(t0);
cbuffer Params : register(b0) { int2 panelSize; int2 sourceSize; int2 origin; float scale; float radius; float opacity; float refraction; float blur; uint tint; };
float4 VS(uint id: SV_VertexID): SV_POSITION {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}
float linearize(float x) { return x <= .04045 ? x/12.92 : pow((x+.055)/1.055,2.4); }
float encoded(float x) { x=round(saturate(x)*4096)/4096; return x <= .0031308 ? x*12.92 : 1.055*pow(x,1/2.4)-.055; }
// The live capture ends immediately above the taskbar. Clamp any outlying
// tap to that edge instead of blending the texture saved at first reveal.
float tap(int2 p,int ch) {
    int2 q=clamp(p,0,sourceSize-1);
    return linearize(liveStrip.Load(int3(q,0))[ch]);
}
float sampleLinear(float2 p,int ch) {
    int2 a=int2(floor(p)); float2 f=p-a;
    return lerp(lerp(tap(a,ch),tap(a+int2(1,0),ch),f.x),lerp(tap(a+int2(0,1),ch),tap(a+1,ch),f.x),f.y);
}
float bell(float v,float peak,float s) { float a=(v-peak)/s; return exp(-.5*a*a); }
float taper(float v,float peak,float spread) { float a=max(0,1-abs(v-peak)/spread); return a*a; }
float4 PS(float4 pos : SV_POSITION) : SV_TARGET {
    float2 halfSize=.5*panelSize;
    float2 local=pos.xy-halfSize;
    float2 q=abs(local)-halfSize+radius;
    float band0=clamp(min(panelSize.x,panelSize.y)*.23,1.2*scale,15*scale);
    float2 legs=max(0,q); float corner=length(legs);
    float depth=radius-corner-min(0,max(q.x,q.y));
    float coverage=saturate(depth+.5);
    float2 n=(corner>0 ? legs/corner : float2(q.x>q.y,q.y>=q.x))*float2(local.x<0?-1:1,local.y<0?-1:1);
    float curvature=4*n.x*n.x*n.y*n.y;
    float band=lerp(band0,band0*1.42,curvature);
    if(coverage<=0 || depth>=band) return 0;
    float rd=max(0,depth)/band;
    float bevel=1-sqrt(rd*(2-rd));
    float shoulder=1-rd*rd*(3-2*rd);
    float top=saturate((-n.y-.58)/.42), bottom=saturate((n.y-.72)/.28);
    float across=pos.x/panelSize.x;
    float key=.38*taper(across,.29,.34)*top*top+.16*taper(across,.79,.25)*bottom*bottom;
    float strength=.86+.58*opacity;
    float lip=bell(depth/scale,.7,.68), inner=shoulder*bell(depth/scale,2.6,1.25);
    float spec=min(.92,(lip+.14*inner)*key*strength);
    float lens=saturate((bevel*(2.35+curvature*.95)+.28*shoulder)*refraction);
    float reflected=(bevel+.17*shoulder)*(.13+.22*curvature)*strength;
    float side=lip*.095*n.x*n.x*strength;
    // Use the existing highlight profile and rounded shape for a quiet
    // decorative seam. Fade the optical contribution before the lower edge.
    const float opticalWeight=1-smoothstep(5.0*scale,8.0*scale,pos.y);
    const float edgeAlpha=coverage*min(.38,spec+side*.50+lip*(.035+.050*bottom));
    const float3 ink=tint>>24 ? float3((tint>>16)&255,(tint>>8)&255,tint&255)/255.0 : float3(1,1,1);
    const float4 decorative=float4(ink*edgeAlpha,edgeAlpha);
    if(opticalWeight<=0)return decorative;
    float a=clamp(spec+lens*(.33+.22*opacity)+reflected+side,0,.63+.3*spec);
    float2 p=floor(pos.xy)+origin;
    float2 tangent=float2(-n.y,n.x)*sqrt(blur)*scale;
    float2 reflection=p+n*(depth+(2+1.1*bevel*band0/scale)*scale);
    float3 outRgb;
    [unroll] for(int ch=0;ch<3;ch++) {
        float2 refractionPoint=p+n*(depth+1.5*scale+bevel*refraction*band0*(1.22+.60*curvature+(ch-1)*.106));
        float col=sampleLinear(refractionPoint,ch);
        if(blur>0) col=(col+sampleLinear(refractionPoint-tangent,ch)+sampleLinear(refractionPoint+tangent,ch))/3;
        col=lerp(col,sampleLinear(reflection,ch),reflected);
        if(tint>>24) col=lerp(col,linearize(((tint>>((2-ch)*8))&255)/255.0),.24);
        col*=1-side;
        outRgb[ch]=coverage*a*encoded(lerp(col,.98,spec));
    }
    return lerp(decorative,float4(outRgb,coverage*a),opticalWeight);
}
