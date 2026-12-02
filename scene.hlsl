// Deterministic procedural block world. Original assets and shaders.
cbuffer Params : register(b0) { float angle; uint tick; uint objects; uint mode; };
Texture2D<uint> pattern : register(t0);
StructuredBuffer<float4> blocks : register(t1);
RWTexture2D<uint> outputPattern : register(u0);
RWByteAddressBuffer arguments : register(u1);
#define DEMO_RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT),RootConstants(num32BitConstants=4,b0),DescriptorTable(SRV(t0,numDescriptors=2)),DescriptorTable(UAV(u0,numDescriptors=2))"
[RootSignature(DEMO_RS)]
[numthreads(8,8,1)]
void CS(uint3 p:SV_DispatchThreadID) {
    if (p.x<32 && p.y<32)
        outputPattern[p.xy]=(p.x+17*p.y+13*tick)&255;
    if (all(p==0)) {
        arguments.Store4(0,uint4(36,objects,0,0));
    }
}
static const float3 corners[8] = {
    float3(-1,-1,-1),float3(1,-1,-1),float3(1,1,-1),float3(-1,1,-1),
    float3(-1,-1,1),float3(1,-1,1),float3(1,1,1),float3(-1,1,1)
};
static const uint inds[36]={0,3,2,0,2,1,4,5,6,4,6,7,0,4,7,0,7,3,1,2,6,1,6,5,0,1,5,0,5,4,3,7,6,3,6,2};
static const float3 normals[6]={float3(0,0,-1),float3(0,0,1),float3(-1,0,0),float3(1,0,0),float3(0,-1,0),float3(0,1,0)};
struct VOut { float4 pos:SV_Position; float3 normal:NORMAL; float3 world:TEXCOORD0; nointerpolation uint mat:TEXCOORD1; };
[RootSignature(DEMO_RS)]
VOut VS(uint v:SV_VertexID,uint instance:SV_InstanceID) {
    VOut o;
    float4 b=blocks[instance];
    float3 p=corners[inds[v]]*0.5+b.xyz;
    o.normal=normals[v/6]; o.world=p; o.mat=(uint)b.w;
    float3 eye=float3(24*cos(angle),20,24*sin(angle));
    float3 forward=normalize(float3(0,2,0)-eye);
    float3 right=normalize(cross(float3(0,1,0),forward));
    float3 up=cross(forward,right);
    float3 q=p-eye;
    float3 view=float3(dot(q,right),dot(q,up),dot(q,forward));
    o.pos=float4(view.x*1.10,view.y*1.96,view.z*100.0/99.9-0.1*100.0/99.9,view.z);
    return o;
}
[RootSignature(DEMO_RS)]
float4 PS(VOut i):SV_Target {
    float3 colors[6]={float3(.33,.63,.19),float3(.46,.29,.16),float3(.48,.49,.52),
        float3(.31,.20,.09),float3(.15,.47,.18),float3(.16,.50,.76)};
    float3 n=normalize(i.normal);
    float ndl=max(dot(n,normalize(float3(-.45,.85,-.25))),0);
    uint2 uv=uint2(abs(i.world.xz)*12.0+abs(i.world.y)*5.0)&31;
    float p=float(pattern.Load(int3(uv,0)))/255.0;
    float tex=lerp(.74,1.0,p);
    float ao=lerp(.78,1.0,saturate((i.world.y+1)/7));
    float3 c=colors[min(i.mat,5)]*tex*ao*(.32+.68*ndl);
    float fog=saturate((length(i.world-float3(24*cos(angle),20,24*sin(angle)))-18)/35);
    return float4(lerp(c,float3(.47,.67,.84),fog),1);
}
