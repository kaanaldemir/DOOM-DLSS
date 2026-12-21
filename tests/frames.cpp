#include "../src/frames.hpp"
#include "../src/sampling.hpp"
#include <cassert>
#include <cstdio>
#include "camera.inc"
int main() {
    static_assert(doom::dlaa.phases==8 && doom::quality.phases==18 &&
                  doom::balanced.phases==24 && doom::performance.phases==32 &&
                  doom::ultraPerformance.phases==72);
    static_assert(doom::quality.render(3840)==2560 && doom::quality.render(2160)==1440 &&
                  doom::quality.render(2560)==1707 && doom::quality.render(1440)==960 &&
                  doom::quality.render(1920)==1280 && doom::quality.render(1080)==720);
    assert(std::abs(doom::quality.mipBias()+1.5849625f)<1e-6f);
    assert(doom::dlaa.mipBias()==-1.f && doom::performance.mipBias()==-2.f);
    cameraTest();
    doom::Frames<int,int> frames;
    auto a=frames.publish(1,1200);
    auto b=frames.publish(2,1201);
    // DOOM can record next frame before submitting the previous post chain.
    frames.pass(1,3);
    frames.pass(3,4);
    frames.pass(4,5);
    assert(frames.find(5)->data==1200 && frames.needsReset(a));
    assert(frames.finish(a) && !frames.finish(a) && !frames.find(5));
    frames.pass(2,5); // No motion blur
    assert(frames.find(5)->data==1201 && !frames.needsReset(b));
    frames.discontinuity();
    assert(frames.needsReset(b) && frames.finish(b));
    frames.publish(1,1202);
    frames.pass(1,4);
    auto replaced=frames.publish(1,1203);
    assert(!frames.find(4) && frames.needsReset(replaced));
    frames.pass(1,3);
    frames.pass(7,3);
    assert(!frames.find(3));
    frames.pass(1,3);
    frames.write(1);
    assert(!frames.find(3));
    frames.publish(1,1204);
    frames.clear();
    assert(!frames.find(1));
    assert(!frames.find(0));
    for(int i=0;i<10000;i++){
        int id=i%2+1;
        auto key=frames.publish(id,i);
        frames.pass(id,4);
        frames.pass(4,5);
        assert(frames.find(5)->data==i);
        assert(frames.needsReset(key)==(i==0));
        assert(frames.finish(key));
    }
    puts("PASS frame ownership, blur on/off, discontinuities, stale writes, teardown and 10000 buffer alternations");
}
