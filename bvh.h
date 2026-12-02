#pragma once
#include <vector>
#include <algorithm>
#include <cstdint>
#include <limits>

// Preorder, stackless BVH: the escape index skips a complete subtree.
// A leaf stores one block's index, while an internal node uses UINT_MAX.
struct BvhNode {float lo[3];uint32_t escape;float hi[3];uint32_t block;};
static_assert(sizeof(BvhNode)==32);
template<class Block> std::vector<BvhNode> buildBvh(const std::vector<Block>& blocks) {
    std::vector<uint32_t> ids(blocks.size());
    for(size_t i=0;i<ids.size();++i)ids[i]=static_cast<uint32_t>(i);
    std::vector<BvhNode> nodes;
    auto coord=[&](uint32_t i,int axis){const auto& b=blocks[i];return axis==0?b.x:axis==1?b.y:b.z;};
    auto build=[&](auto&& self,size_t first,size_t end)->void {
        BvhNode n{};n.block=UINT32_MAX;
        for(int a=0;a<3;++a){n.lo[a]=std::numeric_limits<float>::max();n.hi[a]=-n.lo[a];}
        for(size_t i=first;i<end;++i)for(int a=0;a<3;++a){
            n.lo[a]=std::min(n.lo[a],coord(ids[i],a)-.5f);
            n.hi[a]=std::max(n.hi[a],coord(ids[i],a)+.5f);
        }
        const size_t idx=nodes.size();nodes.push_back(n);
        if(end-first==1)nodes[idx].block=ids[first];
        else {
            int axis=0;for(int a=1;a<3;++a)if(n.hi[a]-n.lo[a]>n.hi[axis]-n.lo[axis])axis=a;
            const size_t mid=first+(end-first)/2;
            std::nth_element(ids.begin()+first,ids.begin()+mid,ids.begin()+end,[&](uint32_t a,uint32_t b){
                float x=coord(a,axis),y=coord(b,axis);return x==y?a<b:x<y;
            });
            self(self,first,mid);self(self,mid,end);
        }
        nodes[idx].escape=static_cast<uint32_t>(nodes.size());
    };
    if(!ids.empty())build(build,0,ids.size());
    return nodes;
}
