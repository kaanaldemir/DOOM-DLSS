#include "../src/camera.hpp"
void cameraTest(){
    doom::Camera c{};
    c[0]={0,0,-1,-3};
    c[1]={-1,1,1,0}; c[2]={1,1,1,0};
    c[4]={-1,-1,1,0}; c[5]={1,-1,1,0};
    c[6]={10000,-300,200,0};
    doom::Matrix u{},m{};
    u[1]={0,0,1,-200};
    u[2]={0.5f,0,0.5f,-5100};
    u[3]={0,-0.5f,0.5f,-250};
    assert(doom::engineMapping(c,u,1,-3,m));
    for(int r=0;r<4;++r) for(int col=0;col<4;++col)
        assert(std::abs(m[r][col]-float(r==col))<1e-5f);
    u[2][3]+=3.f;
    assert(doom::engineMapping(c,u,1,-3,m));
    assert(std::abs(m[2][0]+2.f)<1e-5f && std::abs(m[3][0]-2.f)<1e-5f);
    u[1]={};
    assert(!doom::engineMapping(c,u,1,-3,m));
    puts("PASS identity, translation, large world offsets and invalid camera");
}
