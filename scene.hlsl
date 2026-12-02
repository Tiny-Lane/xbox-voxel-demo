// Deterministic procedural block world. Original assets and shaders.
cbuffer Params : register(b0) { float angle; uint tick; uint objects; uint mode; uint dispatchIndex; uint commandIndex; };
cbuffer FrameSceneCBV : register(b1) { float4 sunDirAndScale; uint frameTick; uint streamGen; uint feedbackCarry; uint frameSalt; };
cbuffer ChunkMaterialCBV : register(b2) { uint chunkId; uint detailFlags; uint chunkSalt; uint chunkPad; };
Texture2D<uint> pattern : register(t0);
StructuredBuffer<float4> blocks : register(t1);
Texture2D<float> aliasSample : register(t5);
Texture2D<float4> hdrSource : register(t6);
Texture2D<uint> streamDetailTex : register(t7);
RWTexture2D<uint> outputPattern : register(u0);
RWByteAddressBuffer arguments : register(u1);
struct Node {float3 lo;uint escape;float3 hi;uint block;};
StructuredBuffer<Node> nodes : register(t2);
Texture2D<float4> material : register(t3);
RWByteAddressBuffer rayCheck : register(u2);
StructuredBuffer<uint> descriptorTag : register(t4);
RWTexture2D<uint> aliasMip0 : register(u3);
RWTexture2D<uint> aliasMip1 : register(u4);
RWTexture2D<float4> hdrTarget : register(u5);
RWTexture2D<float4> auxiliaryTarget : register(u6);
#define DEMO_RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT),RootConstants(num32BitConstants=6,b0),DescriptorTable(SRV(t0,numDescriptors=8)),DescriptorTable(UAV(u0,numDescriptors=7)),DescriptorTable(CBV(b1,numDescriptors=2))"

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
    [loop] while(index<(mode&0x1fffffffu)) {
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
    if (mode&0x40000000u) {
        if (all(p==0)) rayCheck.Store((commandIndex+dispatchIndex)*4,0xecec7000u^dispatchIndex^(tick<<12));
        return;
    }
    if (dispatchIndex&0x80000000u) {
        uint slot=dispatchIndex&0x7fffffffu;
        if (all(p==0)) {
            arguments.Store(slot*32,slot);
            arguments.Store4(slot*32+4,uint4(1,1,1,0));
            rayCheck.Store((commandIndex+slot)*4,0x1d1ec700u^slot^(tick<<12));
        }
        return;
    }
    if (dispatchIndex&0x40000000u) {
        uint slot=dispatchIndex&0x3fffffffu;
        if (all(p==0)) rayCheck.Store((commandIndex+slot)*4,0x57a77000u^slot^(tick<<12));
        return;
    }
    if (dispatchIndex&0x20000000u) {
        if (p.x<32 && p.y<32) aliasMip0[p.xy]=0x3f000000u+((p.x+p.y*32u)<<12)+(tick&0xfffu);
        if (p.x<16 && p.y<16) aliasMip1[p.xy]=0x3f400000u+((p.x+p.y*16u)<<11)+(tick&0x7ffu);
        return;
    }
    if (dispatchIndex&0x10000000u) {
        if (p.x<32 && p.y<32) {
            uint i=p.x+p.y*32;
            rayCheck.Store((commandIndex+i)*4,asuint(aliasSample.Load(int3(p.xy,0))));
            if (p.x<16 && p.y<16) {
                uint j=p.x+p.y*16;
                rayCheck.Store((commandIndex+1024+j)*4,asuint(aliasSample.Load(int3(p.xy,1))));
            }
        }
        return;
    }
    if (dispatchIndex&0x08000000u) {
        if (p.x<4 && p.y<4) {
            hdrTarget[p.xy]=float4(0.125+0.0625*p.x,0.25+0.0625*p.y,0.5,1.0);
            auxiliaryTarget[p.xy]=float4(0.5+0.0625*p.x,0.75+0.0625*p.y,0.25,1.0);
        }
        return;
    }
    if (p.x<32 && p.y<32) {
        outputPattern[p.xy]=(p.x+17*p.y+13*tick)&255;
        uint i=p.x+p.y*32;
        uint hit=traceVoxel(float3(float(p.x)-15.85,30,float(p.y)-15.85),float3(0,-1,0));
        uint reflected=traceVoxel(float3(float(p.x)-15.85,.625,float(p.y)-15.85),reflect(float3(.25,-.6,.45),float3(0,1,0)));
        rayCheck.Store4(i*16,uint4(hit,asuint(blocks[i%objects].w),reflected,0));
    }
    if (all(p==0)) {
        arguments.Store4(0,uint4(36,objects,0,0));
        uint cbvTag = (frameSalt & 0xfffu) ^ ((chunkSalt & 0xffu) << 4);
        rayCheck.Store((commandIndex+dispatchIndex)*4,descriptorTag[0]^(tick<<12)^cbvTag);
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
float4 shadeVoxel(VOut i) {
    float3 colors[6]={float3(.33,.63,.19),float3(.46,.29,.16),float3(.48,.49,.52),
        float3(.31,.20,.09),float3(.15,.47,.18),float3(.16,.50,.76)};
    float3 n=normalize(i.normal);
    float ndl=max(dot(n,normalize(sunDirAndScale.xyz)),0);
    uint2 uv=uint2(abs(i.world.xz)*12.0+abs(i.world.y)*5.0)&31;
    float p=float(pattern.Load(int3(uv,0)))/255.0;
    float tex=lerp(.74,1.0,p);
    float ao=lerp(.78,1.0,saturate((i.world.y+1)/7));
    float3 albedo=material.Load(int3(uint2(abs(i.world.xz)*8.0)&255,0)).rgb;
    float detailMod=1.0;
    if((detailFlags&1u)!=0u){
        uint dt=streamDetailTex.Load(int3(uv,0));
        detailMod=lerp(0.95,1.0,float(dt&255u)/255.0);
    }
    float3 c=colors[min(i.mat,5)]*tex*ao*(.32+.68*ndl)*lerp(.55,1.0,albedo)*detailMod*sunDirAndScale.w;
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
[RootSignature(DEMO_RS)]
float4 PS(VOut i):SV_Target { return shadeVoxel(i); }
struct HdrOut { float4 color:SV_Target0; float4 auxiliary:SV_Target1; };
[RootSignature(DEMO_RS)]
HdrOut PSHDR(VOut i) {
    HdrOut o;
    o.color=shadeVoxel(i)*2.0;
    float3 n=normalize(i.normal);
    o.auxiliary=float4(n*0.5+0.5,1.0);
    return o;
}
struct ResolveOut { float4 pos:SV_Position; };
[RootSignature(DEMO_RS)]
ResolveOut VSResolve(uint vertex:SV_VertexID) {
    float2 positions[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};
    ResolveOut o;
    o.pos=float4(positions[vertex],0,1);
    return o;
}
[RootSignature(DEMO_RS)]
float4 PSResolve(float4 position:SV_Position):SV_Target {
    float3 hdr=hdrSource.Load(int3(int2(position.xy),0)).rgb;
    return float4(hdr/(1.0+hdr),1.0);
}
