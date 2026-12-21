// Standalone driver for the real package configuration code. No Vulkan hooks.
#define DOOM_DROPIN
#include "../src/adapter.cpp"

static unsigned generated{};
static bool rejectOptions=false;
static unsigned limitGenerated{};
static sl::Result FakeState(const sl::ViewportHandle&,sl::DLSSGState& caps,const sl::DLSSGOptions*){
    caps.numFramesToGenerateMax=limitGenerated;
    return sl::Result::eOk;
}
static sl::Result FakeOptions(const sl::ViewportHandle&,const sl::DLSSGOptions& opts){
    if(rejectOptions)return sl::Result::eErrorInvalidParameter;
    generated=opts.numFramesToGenerate;
    return sl::Result::eOk;
}
int main(){
    for(auto name:{L"NVIDIA GeForce RTX 2080 Ti",L"NVIDIA GeForce RTX 3060 Laptop GPU",L"NVIDIA GeForce RTX 4070 SUPER",L"NVIDIA GeForce RTX 5080"}){
        const unsigned series=RtxSeries(name);
        if(series!=unsigned(name[19]-L'0')*10)return 10;
        for(unsigned n=2;n<=6;++n){
            if(NeedsUnlocker(series,true,n,true)!=(series<40 || (series==40 && n>=3)))return 11;
            if(NeedsUnlocker(series,false,n,true) || NeedsUnlocker(series,true,n,false))return 12;
        }
    }
    if(RtxSeries(L"NVIDIA RTX 4000 Ada Generation") || RtxSeries(L"GeForce GTX 1660"))return 13;
    if(FrameIntervalUs(0,6)!=0 || FrameIntervalUs(237,4)!=16878 ||
       FrameIntervalUs(240,6)!=25000 || FrameIntervalUs(144,1)!=6945)return 16;
    fpsLimit=237;
    limitIncludesFG=true;
    streamline.getFrameGenerationState=FakeState;
    streamline.setFrameGenerationOptions=FakeOptions;
    for(requestedMultiplier=2;requestedMultiplier<=6;++requestedMultiplier){
        for(limitGenerated=0;limitGenerated<=5;++limitGenerated){
            generated=0;
            SetGenerationEnabled(true);
            if(generated!=std::min(requestedMultiplier-1,limitGenerated) || generationActive!=bool(limitGenerated))return 14;
            const unsigned factor=generated+1;
            if(pacingFactor.load()!=factor)return 17;
            if(FrameIntervalUs(fpsLimit,pacingFactor.load())!=(factor*1000000+236)/237)return 18;
            SetGenerationEnabled(false);
            if(pacingFactor.load()!=1)return 19;
            if(FrameIntervalUs(fpsLimit,pacingFactor.load())!=4220)return 20;
            if(generationActive)return 15;
        }
    }
    requestedMultiplier=6;
    limitGenerated=3;
    rejectOptions=true;
    SetGenerationEnabled(true);
    if(generationActive || pacingFactor.load()!=1)return 21;
    rejectOptions=false;
    SetGenerationEnabled(true);
    if(!generationActive || pacingFactor.load()!=4)return 22;
    rejectOptions=true;
    SetGenerationEnabled(false);
    if(!generationActive || pacingFactor.load()!=4)return 23;
    rejectOptions=false;
    SetGenerationEnabled(false);
    limitIncludesFG=false;
    SetGenerationEnabled(true);
    if(!generationActive || pacingFactor.load()!=1)return 24;
    SetGenerationEnabled(false);
    requestedMultiplier=activeMultiplier=2;
    loaderModule=GetModuleHandleW(nullptr);
    if(!ConfigurePackage()){
        std::puts("inactive");
        return 0;
    }
    if(superResolution && mode!=&modes[1])std::printf("%ls=%ux%u ",mode->key,sceneSampling.render(3840),sceneSampling.render(2160));
    if(requestedMultiplier!=2)std::printf("Multiplier=%u ",requestedMultiplier);
    if(!autoUnlocker)std::printf("NativeOnly ");
    if(!limitIncludesFG)std::printf("Legacy ");
    if(taaPath)std::printf("TAA=%u ",taaPath);
    std::printf("SR=%d FG=%d preset=%u limit=%u phases=%u\n",int(superResolution),
        int(tryTwoTimesFrameGeneration),unsigned(qualityPreset),fpsLimit,sceneSampling.phases);
    return 0;
}
