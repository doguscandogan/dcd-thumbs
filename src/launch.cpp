// Runs DcdThumbsWorker.exe for one picture.
#include "common.h"

struct Handle {
    HANDLE h = nullptr;
    ~Handle() {
        if (h) CloseHandle(h);
    }
    operator HANDLE() const { return h; }
};
struct View {
    void* p = nullptr;
    ~View() {
        if (p) UnmapViewOfFile(p);
    }
};

// Decoding untrusted PDF, SVG and image data happens in DcdThumbsWorker.exe, next to this DLL. It gets one job, a
// memory limit and a time limit, and is ended when either runs out. kind: 'P' PDF, 'A' the same on a transparent page,
// 'S' SVG, 'Z' zip, 'I' previews.
HBITMAP inWorker(char kind, u64 size, const std::function<void(BYTE*)>& fill, int cx) {
    if (!size) throw Bad();
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    Handle in, out, job;
    View inView, outView;
    in.h = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, (DWORD)(size >> 32), (DWORD)size, nullptr);
    size_t outSize = 8 + (size_t)cx * cx * 4;
    out.h = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, (DWORD)outSize, nullptr);
    if (!in || !out) throw std::bad_alloc();
    inView.p = MapViewOfFile(in, FILE_MAP_WRITE, 0, 0, 0);
    outView.p = MapViewOfFile(out, FILE_MAP_READ, 0, 0, 0);
    if (!inView.p || !outView.p) throw std::bad_alloc();
    fill((BYTE*)inView.p);

    job.h = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {};
    lim.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    lim.BasicLimitInformation.ActiveProcessLimit = 1;
    lim.ProcessMemoryLimit = (SIZE_T)1536 << 20;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim)) throw Bad();

    HMODULE self;
    wchar_t exe[MAX_PATH], args[128];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)&inWorker, &self))
        throw Bad();
    DWORD len = GetModuleFileNameW(self, exe, MAX_PATH);
    if (!len || len >= MAX_PATH || !PathRemoveFileSpecW(exe) || !PathAppendW(exe, L"DcdThumbsWorker.exe")) throw Bad();
    swprintf_s(args, L"DcdThumbsWorker %llu %llu %llu %c %d", (u64)in.h, (u64)out.h, size, (wchar_t)kind, cx);

    SIZE_T need = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &need);
    Bytes attrs(need);
    STARTUPINFOEXW si = {};
    PROCESS_INFORMATION pi = {};
    HANDLE pass[2] = {in, out};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_FORCEOFFFEEDBACK;
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attrs.data();
    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &need)) throw Bad();
    BOOL ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass,
                                        nullptr, nullptr) &&
              CreateProcessW(exe, args, nullptr, nullptr, TRUE,
                             CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                             &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(si.lpAttributeList);
    if (!ok) throw Bad();
    Handle process, thread;
    process.h = pi.hProcess;
    thread.h = pi.hThread;
    DWORD code = 1;
    if (!AssignProcessToJobObject(job, process) || ResumeThread(thread) == (DWORD)-1 ||
        WaitForSingleObject(process, 10000) != WAIT_OBJECT_0) {
        TerminateProcess(process, 1);
        throw Bad();
    }
    if (!GetExitCodeProcess(process, &code) || code) throw Bad();

    int w = ((const int*)outView.p)[0], h = ((const int*)outView.p)[1];
    if (w < 1 || h < 1 || w > cx || h > cx) throw Bad();
    BYTE* d;
    HBITMAP b = makeBitmap(w, h, &d);
    memcpy(d, (const BYTE*)outView.p + 8, (size_t)w * h * 4);
    if (shades(d, (size_t)w * h).empty) {  // nothing to see: keep the normal icon
        DeleteObject(b);
        throw Bad();
    }
    if (kind == 'S')
        keepVisible(d, w, h, 10, 40);
    else if (kind != 'A')
        keepVisible(d, w, h, 80, 80);
    return b;
}
