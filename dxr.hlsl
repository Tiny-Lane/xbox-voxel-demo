RaytracingAccelerationStructure scene : register(t0);
RWByteAddressBuffer hits : register(u0);
[RootSignature("DescriptorTable(SRV(t0)),DescriptorTable(UAV(u0))")]
[numthreads(8,1,1)]
void CS(uint3 id:SV_DispatchThreadID) {
    RayDesc ray;
    ray.Origin=float3(id.x%2==0?0.25:2.0,0.25,-2.0);
    ray.Direction=float3(0,0,1);
    ray.TMin=0.01;ray.TMax=10.0;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(scene,RAY_FLAG_NONE,0xff,ray);
    while(q.Proceed()) {}
    hits.Store(id.x*4,q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?1:0);
}
