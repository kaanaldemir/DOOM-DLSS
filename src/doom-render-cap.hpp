class RenderFramePacer
{
public:
    ~RenderFramePacer()
    {
        if (timer)
            CloseHandle(timer);
    }

    void WaitForNextFrame(unsigned intervalUs)
    {
        if (!intervalUs)
            return;
        using namespace std::chrono;
        const auto interval = microseconds(intervalUs);
        if(lastInterval!=intervalUs){
            lastInterval=intervalUs;
            nextPresent={};
        }
        const auto now = steady_clock::now();
        if (nextPresent.time_since_epoch().count() == 0 || now >= nextPresent + interval)
        {
            nextPresent = now + interval;
            return;
        }
        if (now < nextPresent)
        {
            if (!timer)
                timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS);
            const auto remaining = duration_cast<nanoseconds>(nextPresent - now).count();
            LARGE_INTEGER wake{};
            wake.QuadPart = -static_cast<LONGLONG>((remaining + 99) / 100);
            if (timer && SetWaitableTimer(timer, &wake, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, INFINITE);
            else
                Sleep(static_cast<DWORD>((remaining + 999999) / 1000000));
        }
        nextPresent += interval;
    }

private:
    unsigned lastInterval=0;
    HANDLE timer = nullptr;
    std::chrono::steady_clock::time_point nextPresent{};
};
