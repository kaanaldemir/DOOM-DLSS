// Included inside the adapter namespace for the standalone package only.
HMODULE loaderModule{};
unsigned taaPath{};
bool autoUnlocker=true;
wchar_t packagePath[MAX_PATH]{},runtimePath[MAX_PATH]{},packageLog[MAX_PATH]{},ngxPath[MAX_PATH]{};
const wchar_t *featurePaths[]={runtimePath};
NVSDK_NGX_FeatureCommonInfo packageFeatures{};
void Log(const char*,...);

bool ChildPath(wchar_t (&dest)[MAX_PATH],const wchar_t *base,const wchar_t *name){
    int n=_snwprintf(dest,MAX_PATH,L"%ls\\%ls",base,name);
    return n>0 && n<MAX_PATH;
}
DWORD GetDriverPath(wchar_t (&out)[MAX_PATH]){
    wchar_t dir[MAX_PATH]{};
    DWORD bytes=sizeof(dir);
    if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore",L"FullPath",
        RRF_RT_REG_SZ,nullptr,dir,&bytes)!=ERROR_SUCCESS || !ChildPath(out,dir,L"_nvngx.dll"))return 0;
    return DWORD(wcslen(out));
}
bool ConfigurePackage(){
    wchar_t dll[MAX_PATH]{},ini[MAX_PATH]{},driver[MAX_PATH]{};
    const DWORD n=GetModuleFileNameW(loaderModule,dll,MAX_PATH);
    if(!n || n>=MAX_PATH)return false;
    auto slash=wcsrchr(dll,L'\\');
    if(!slash)return false;
    *slash=0;
    if(!ChildPath(packagePath,dll,L"Mods\\dlss") ||
       !ChildPath(ini,packagePath,L"settings.ini") ||
       !ChildPath(packageLog,packagePath,L"logs.log") ||
       !ChildPath(runtimePath,packagePath,L"streamline") ||
       !ChildPath(ngxPath,runtimePath,L"ngx-data"))return false;
    if(auto f=_wfopen(packageLog,L"w"))fclose(f);
    auto file=CreateFileW(ini,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file!=INVALID_HANDLE_VALUE){
        auto item=FindResourceW(loaderModule,MAKEINTRESOURCEW(110),MAKEINTRESOURCEW(10));
        auto bytes=item?SizeofResource(loaderModule,item):0;
        auto defaults=item?LockResource(LoadResource(loaderModule,item)):nullptr;
        DWORD count=0;
        bool ok=defaults && bytes && WriteFile(file,defaults,bytes,&count,nullptr) && count==bytes;
        CloseHandle(file);
        if(!ok){Log("Could not write settings.ini\n");return false;}
    }else if(GetLastError()!=ERROR_FILE_EXISTS){
        Log("Cannot create settings.ini\n");
        return false;
    }
    if(GetPrivateProfileIntW(L"General",L"Enabled",1,ini)!=1){Log("Disabled in settings.ini\n");return false;}
    // Existing preview INIs used Multiplier=1 for off and kept the cap under FG.
    wchar_t factor[16]{},helper[16]{};
    GetPrivateProfileStringW(L"FrameGeneration",L"Multiplier",L"",factor,16,ini);
    const bool legacyOff=!wcscmp(factor,L"1") || !wcscmp(factor,L"0");
    const bool valid=factor[0]>=L'2' && factor[0]<=L'6' && !factor[1];
    requestedMultiplier=valid ? unsigned(factor[0]-L'0') : 2u;
    if(*factor && !valid && !legacyOff)Log("Invalid FG multiplier. Use 2 to 6. Using 2x.\n");
    GetPrivateProfileStringW(L"FrameGeneration",L"Unlocker",L"Auto",helper,16,ini);
    autoUnlocker=!_wcsicmp(helper,L"Auto");
    if(!autoUnlocker && _wcsicmp(helper,L"Off"))Log("Invalid Unlocker value. Using native only.\n");
    const auto sr=GetPrivateProfileIntW(L"DLSS",L"Enabled",1,ini);
    // Old INIs paired an FG-local render limit with the multiplier as a switch.
    wchar_t oldFgLimit[32]{},oldGeneralLimit[32]{};
    const bool hasOldFgLimit=GetPrivateProfileStringW(L"FrameGeneration",L"RenderLimit",L"",oldFgLimit,32,ini)!=0;
    const bool hasOldGeneralLimit=GetPrivateProfileStringW(L"General",L"RenderLimit",L"",oldGeneralLimit,32,ini)!=0;
    wchar_t limitText[32]{};
    const bool explicitLimit=GetPrivateProfileStringW(L"General",L"ReflexFPSLimit",L"",limitText,32,ini)!=0;
    const bool legacyFg=!explicitLimit && hasOldFgLimit && valid;
    const auto fg=GetPrivateProfileIntW(L"FrameGeneration",L"Enabled",legacyFg?1:0,ini);
    // A legacy RenderLimit counts rendered frames. ReflexFPSLimit includes generated frames.
    limitIncludesFG=explicitLimit || (!hasOldGeneralLimit && !hasOldFgLimit);
    unsigned limit=360;
    if(!limitIncludesFG){
        const auto section=hasOldGeneralLimit?L"General":L"FrameGeneration";
        limit=GetPrivateProfileIntW(section,L"RenderLimit",0,ini);
    }else if(explicitLimit){
        limit=0;
        for(auto p=limitText; *p; ++p){
            if(*p<L'0'||*p>L'9'||limit>1200){limit=1201; break;}
            limit=limit*10+unsigned(*p-L'0');
        }
    }
    if(sr>1 || fg>1 || (limit && (limit<30 || limit>(limitIncludesFG?1200u:200u)))){
        Log("Invalid settings.ini. Use Enabled 0 or 1, ReflexFPSLimit 0 or 30 to 1200, legacy RenderLimit 0 or 30 to 200.\n");
        return false;
    }
    if(!sr && !fg){Log("DLSS and FG both disabled. Leaving DOOM unchanged.\n");return false;}
    auto readRoute=[&](const wchar_t *name){
        wchar_t route[16]{};
        GetPrivateProfileStringW(L"General",name,L"0",route,16,ini);
        if(!wcscmp(route,L"1"))return 1u;
        if(!wcscmp(route,L"2"))return 2u;
        if(wcscmp(route,L"0"))Log("Invalid %ls. Letting DOOM decide.\n",name);
        return 0u;
    };
    taaPath=readRoute(L"TAAPath");
    Log("TAAPath=%u (%s)\n",taaPath,taaPath==1?"graphics":taaPath==2?"compute":"game controlled");
    wchar_t modeName[48]{};
    GetPrivateProfileStringW(L"DLSS",L"Mode",L"DLAA",modeName,48,ini);
    if(!_wcsicmp(modeName,L"Ultra Performance"))wcscpy_s(modeName,48,L"UltraPerformance");
    mode=nullptr;
    for(const auto &m:modes)if(!_wcsicmp(m.key,modeName)){mode=&m;break;}
    if(!mode){
        Log("Unknown DLSS mode. Using DLAA.\n");
        mode=&modes[1];
    }
    sceneSampling=mode->sampling;
    wchar_t preset[32]{};
    GetPrivateProfileStringW(L"DLSS",L"Preset",L"J",preset,32,ini);
    qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
    if(!_wcsicmp(preset,L"J"))qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_J;
    else if(!_wcsicmp(preset,L"K"))qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_K;
    else if(!_wcsicmp(preset,L"L"))qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_L;
    else if(!_wcsicmp(preset,L"M"))qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_M;
    else if(_wcsicmp(preset,L"Auto")){
        Log("Unknown DLSS preset. Using J.\n");
        qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_J;
        wcscpy_s(preset,32,L"J");
    }
    if(!GetDriverPath(driver) || GetFileAttributesW(driver)==INVALID_FILE_ATTRIBUTES){
        Log("NVIDIA NGX driver unavailable\n");return false;
    }
    for(auto name:{L"nvngx_dlss.dll",L"nvngx_dlssg.dll",L"sl.common.dll",L"sl.dlss_g.dll",
                   L"sl.interposer.dll",L"sl.pcl.dll",L"sl.reflex.dll"}){
        if(!fg && (!wcscmp(name,L"nvngx_dlssg.dll") || !wcscmp(name,L"sl.dlss_g.dll")))continue;
        if(!sr && !wcscmp(name,L"nvngx_dlss.dll"))continue;
        wchar_t path[MAX_PATH]{};
        if(!ChildPath(path,runtimePath,name) || GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES){
            Log("Missing streamline/%ls\n",name);return false;
        }
    }
    packageFeatures.PathListInfo={featurePaths,1};
    fpsLimit=limit;
    superResolution=sr!=0;
    if(!superResolution)sceneSampling=doom::dlaa; // Native dimensions only. No NGX SR or DLAA feature.
    tryTwoTimesFrameGeneration=fg!=0;
    prepareFgCompositor=tryTwoTimesFrameGeneration;
    testReflexFrameLimit=limit!=0;
    Log("DOOM DLSS 4.5. SR %s, preset %ls, FG %s, requested %ux, %s FPS limit=%u, Reflex Low Latency\n",
        sr?mode->label:"off",sr?preset:L"unused",fg?"on":"off",fg?requestedMultiplier:1u,limitIncludesFG?"output":"legacy render",limit);
    return true;
}

// Only the TAA decision in EncodeTemporal. The global r_computePostProcess
// also controls blur, color grading and multiple unrelated passes.
bool SelectTemporalPath(unsigned char *image){
    constexpr unsigned char selector[]={0x83,0x3d,0x8c,0xcd,0xeb,0x04,0x00,0x75,0x3b};
    auto *site=image+0x186c6dd;
    if(std::memcmp(site,selector,sizeof(selector))!=0)return false;
    auto *branch=site+7;
    DWORD old{},ignored{};
    if(!VirtualProtect(branch,2,PAGE_EXECUTE_READWRITE,&old))return false;
    branch[0]=taaPath==2 ? 0xeb : 0x90;
    branch[1]=taaPath==2 ? 0x3b : 0x90;
    FlushInstructionCache(GetCurrentProcess(),branch,2);
    VirtualProtect(branch,2,old,&ignored);
    return true;
}
