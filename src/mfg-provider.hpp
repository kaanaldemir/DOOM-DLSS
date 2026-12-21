// Loaded before Streamline discovers its plugins, outside DllMain. Select the
// provider once per process. Never change the user's driver profile.
unsigned RtxSeries(const wchar_t *description){
    const auto tag=wcsstr(description,L"GeForce RTX ");
    if(!tag) return 0;
    const auto p=tag+12;
    for(int i=0;i<4;i++) if(p[i]<L'0' || p[i]>L'9') return 0;
    if(p[4] && p[4]!=L' ')return 0;
    return unsigned(p[0]-L'0')*10+unsigned(p[1]-L'0');
}

bool NeedsUnlocker(unsigned series, bool fg, unsigned multiplier, bool automatic){
    return automatic && fg && (series==20 || series==30 || (series==40 && multiplier>2));
}

unsigned DetectGeForce(){
    // Enumerate without creating a DX device. Skip software and iGPUs. Do
    // not guess the selected GPU on a mixed-generation NVIDIA system.
    const auto lib=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return 0;
    auto create=reinterpret_cast<decltype(&CreateDXGIFactory1)>(GetProcAddress(lib,"CreateDXGIFactory1"));
    IDXGIFactory1 *factory{};
    unsigned series=0;
    if(create && SUCCEEDED(create(__uuidof(IDXGIFactory1),reinterpret_cast<void**>(&factory)))){
        for(UINT i=0;;++i){
            IDXGIAdapter1 *adapter{};
            if(FAILED(factory->EnumAdapters1(i,&adapter)))break;
            DXGI_ADAPTER_DESC1 desc{};
            const auto result=adapter->GetDesc1(&desc);
            adapter->Release();
            if(FAILED(result) || (desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE) || desc.VendorId!=0x10de)continue;
            const unsigned current=RtxSeries(desc.Description);
            Log("NVIDIA adapter %ls, RTX series %u\n",desc.Description,current);
            if(!current || (series && series!=current)){series=0;break;}
            series=current;
        }
        factory->Release();
    }
    FreeLibrary(lib);
    return series;
}

void PrepareMfgProvider(){
    if(!tryTwoTimesFrameGeneration || !autoUnlocker)return;
    const unsigned series=DetectGeForce();
    if(!NeedsUnlocker(series,true,requestedMultiplier,autoUnlocker)){
        Log("MFG provider: native, unlocker inactive, requested %ux\n",requestedMultiplier);
        return;
    }
    wchar_t path[MAX_PATH]{};
    if(!ChildPath(path,packagePath,L"unlocker\\MFGUnlocker.dll"))return;
    // The helper owns its process lifetime and handles installed duplicates.
    static const auto helper=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!helper)Log("Unable to load MFGUnlocker.dll (%lu). Checking native support.\n",GetLastError());
    else Log("MFG Unlocker loaded for RTX %u, requested %ux. Vulkan support experimental.\n",series,requestedMultiplier);
}
