Texture2D<float4> liveStrip : register(t1);
cbuffer Hybrid : register(b1) { int2 liveOrigin; int2 liveSize; float fadeFrom; float fadeTo; int mode; int unused; };

Texture2D<float4> backdrop : register(t0);
cbuffer Params : register(b0) { int2 panelSize; int2 sourceSize; int2 origin; float scale; float radius; float opacity; float refraction; float blur; uint tint; };
float4 VS(uint id: SV_VertexID): SV_POSITION {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}
float linearize(float x) { return x <= .04045 ? x/12.92 : pow((x+.055)/1.055,2.4); }
float encoded(float x) { x=round(saturate(x)*4096)/4096; return x <= .0031308 ? x*12.92 : 1.055*pow(x,1/2.4)-.055; }
float tap(int2 p,int ch,float w) {
    int2 q=clamp(p,0,sourceSize-1);
    float old=linearize(backdrop.Load(int3(q,0))[ch]);
    int2 s=q-liveOrigin;
    if(w<=0 || any(s<0) || any(s>=liveSize))return old;
    float fresh=linearize(liveStrip.Load(int3(s,0))[ch]);
    return lerp(old,fresh,w);
}
float sampleLinear(float2 p,int ch,float w) {
    int2 a=int2(floor(p)); float2 f=p-a;
    return lerp(lerp(tap(a,ch,w),tap(a+int2(1,0),ch,w),f.x),lerp(tap(a+int2(0,1),ch,w),tap(a+1,ch,w),f.x),f.y);
}
float bell(float v,float peak,float s) { float a=(v-peak)/s; return exp(-.5*a*a); }
float taper(float v,float peak,float spread) { float a=max(0,1-abs(v-peak)/spread); return a*a; }
float4 originalOptics(float4 pos,float w) {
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
        float col=sampleLinear(refractionPoint,ch,w);
        if(blur>0) col=(col+sampleLinear(refractionPoint-tangent,ch,w)+sampleLinear(refractionPoint+tangent,ch,w))/3;
        col=lerp(col,sampleLinear(reflection,ch,w),reflected);
        if(tint>>24) col=lerp(col,linearize(((tint>>((2-ch)*8))&255)/255.0),.24);
        col*=1-side;
        outRgb[ch]=coverage*a*encoded(lerp(col,.98,spec));
    }
    return lerp(decorative,float4(outRgb,coverage*a),opticalWeight);
}

float4 PS(float4 pos : SV_POSITION) : SV_TARGET {
    float topWeight=0;
    if(pos.y>=8.0*scale)return originalOptics(pos,0);
    if(mode==1)topWeight=pos.y<fadeTo?1:0;
    if(mode!=2)return originalOptics(pos,topWeight);
    topWeight=1-smoothstep(fadeFrom,fadeTo,pos.y);
    if(topWeight<=0)return originalOptics(pos,0);
    if(topWeight>=1)return originalOptics(pos,1);
    return lerp(originalOptics(pos,0),originalOptics(pos,1),topWeight);
}
