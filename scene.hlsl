// Deterministic procedural block world. Original assets and shaders.
cbuffer Params : register(b0) { float angle; uint tick; uint objects; uint mode; uint dispatchIndex; };
Texture2D<uint> pattern : register(t0);
StructuredBuffer<float4> blocks : register(t1);
RWTexture2D<uint> outputPattern : register(u0);
RWByteAddressBuffer arguments : register(u1);
struct Node {float3 lo;uint escape;float3 hi;uint block;};
StructuredBuffer<Node> nodes : register(t2);
Texture2D<float4> material : register(t3);
RWByteAddressBuffer rayCheck : register(u2);
StructuredBuffer<uint> descriptorTag : register(t4);
#define DEMO_RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT),RootConstants(num32BitConstants=5,b0),DescriptorTable(SRV(t0,numDescriptors=5)),DescriptorTable(UAV(u0,numDescriptors=3))"

// Stackless traversal of actual scene bounds. The escape index skips a subtree.
// No vendor instruction or hardware DXR is implied by this software path.
uint traceVoxel(float3 origin,float3 direction) {
    float3 d=direction;
    d.x=abs(d.x)<1e-7?1e-7:d.x;
    d.y=abs(d.y)<1e-7?1e-7:d.y;
    d.z=abs(d.z)<1e-7?1e-7:d.z;
    float3 inv=1.0/d;
    float closest=1000.0;
    uint hit=0, index=0;
    [loop] while(index<(mode&0x7fffffffu)) {
        Node n=nodes[index];
        float3 a=(n.lo-origin)*inv,b=(n.hi-origin)*inv;
        float3 enter=min(a,b),leave=max(a,b);
        float nearT=max(max(enter.x,enter.y),enter.z);
        float farT=min(min(leave.x,leave.y),leave.z);
        if(farT<max(nearT,0.001)||nearT>closest){index=n.escape;continue;}
        if(n.block!=0xffffffff) {
            if(nearT>0.001 && (nearT<closest || (nearT==closest && n.block+1<hit))){
                closest=nearT;hit=n.block+1;
            }
        }
        ++index;
    }
    return hit;
}
[RootSignature(DEMO_RS)]
[numthreads(8,8,1)]
void CS(uint3 p:SV_DispatchThreadID) {
    if (p.x<32 && p.y<32) {
        outputPattern[p.xy]=(p.x+17*p.y+13*tick)&255;
        uint i=p.x+p.y*32;
        uint hit=traceVoxel(float3(float(p.x)-15.85,30,float(p.y)-15.85),float3(0,-1,0));
        uint reflected=traceVoxel(float3(float(p.x)-15.85,.625,float(p.y)-15.85),reflect(float3(.25,-.6,.45),float3(0,1,0)));
        rayCheck.Store4(i*16,uint4(hit,asuint(blocks[i%objects].w),reflected,0));
    }
    if (all(p==0)) {
        arguments.Store4(0,uint4(36,objects,0,0));
        rayCheck.Store(16384+dispatchIndex*4,descriptorTag[0]);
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
    float4 b=blocks[instance+dispatchIndex];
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
    float3 albedo=material.Load(int3(uint2(abs(i.world.xz)*8.0)&255,0)).rgb;
    float3 c=colors[min(i.mat,5)]*tex*ao*(.32+.68*ndl)*lerp(.55,1.0,albedo);
    if((mode&0x80000000u)!=0 && i.mat==5 && n.y>.5){
        float3 incident=normalize(i.world-float3(24*cos(angle),20,24*sin(angle)));
        uint hit=traceVoxel(i.world+n*.025,reflect(incident,n));
        float3 reflected=float3(.47,.67,.84);
        if(hit!=0)reflected=colors[min((uint)blocks[hit-1].w,5)];
        c=lerp(c,reflected,.55);
    }
    float fog=saturate((length(i.world-float3(24*cos(angle),20,24*sin(angle)))-18)/35);
    return float4(lerp(c,float3(.47,.67,.84),fog),1);
}
