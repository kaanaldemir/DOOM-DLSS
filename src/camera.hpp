#pragma once
#include <array>
#include <cmath>
namespace doom {
using Row=std::array<float,4>;
using Camera=std::array<Row,7>;
using Matrix=std::array<Row,4>;

// The reciprocal of linear depth is affine in clip Z. Expand DOOM's frustum
// rays and the previous UV transform into one homogeneous transform. Use
// double intermediates because world coordinates can be large.
inline bool engineMapping(const Camera &c, const Matrix &uniforms, double priorZ,
                          double priorOffset, Matrix &out) {
    const double d=c[0][3];
    if(!std::isfinite(d) || std::abs(d)<1e-7) return false;
    const auto &w=uniforms[1], &x=uniforms[2], &y=uniforms[3];
    const double scale=std::hypot(w[0],w[1],w[2]);
    if(!(scale>1e-8)) return false;
    for(int row=0;row!=4;++row){
        std::array<double,4> h{};
        h[3]=row==2 ? 1.0/d : row==3 ? c[0][2]/d : 0;
        for(int i=0;i!=3;++i) {
            const double tl=c[1][i],tr=c[2][i],bl=c[4][i],br=c[5][i];
            double ray=0;
            if(row==0) ray=(tr+br-tl-bl)*0.25;
            if(row==1) ray=(tl+tr-bl-br)*0.25;
            if(row==3) ray=(tl+tr+bl+br)*0.25;
            h[i]=ray+c[6][i]*h[3];
        }
        const auto dot=[&](const Row& v) {
            return (v[0]*h[0]+v[1]*h[1]+v[2]*h[2]+v[3]*h[3])/scale;
        };
        const double pw=dot(w);
        out[row]={float(2*dot(x)-pw),float(pw-2*dot(y)),
                  float(priorZ*pw+priorOffset*h[3]),float(pw)};
        for(auto v:out[row]) if(!std::isfinite(v)) return false;
    }
    return true;
}
}
