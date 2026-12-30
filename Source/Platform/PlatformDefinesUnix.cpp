#if defined(IS_MACOS_BUILD) || defined(IS_LINUX_BUILD)

#include "Headers/PlatformDefinesUnix.h"

#include <unistd.h>
#include <signal.h>
#include <unistd.h>
#include "Utility/Headers/Localization.h"

#if defined(IS_MACOS_BUILD)

#if !defined(__APPLE__)
#error "IS_MACOS_BUILD is defined, but __APPLE__ is not! Please check your build configuration."
#endif //!__APPLE__

#include <Carbon/Carbon.h>
#include <sys/sysctl.h>

#else //IS_MACOS_BUILD


#if defined(HAS_WAYLAND_LIB)
#include <wayland-client.h>
#else //HAS_WAYLAND_LIB
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
#error "SDL_VIDEO_DRIVER_WAYLAND is defined, but HAS_WAYLAND_LIB is not. Please ensure that the Wayland library is linked correctly."
#endif //SDL_VIDEO_DRIVER_WAYLAND
#endif //HAS_WAYLAND_LIB

#include <malloc.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <X11/Xlib.h>

#endif //IS_MACOS_BUILD

int _vscprintf (const char * format, va_list pargs)
{
    int retval;
    va_list argcopy;
    va_copy(argcopy, pargs);
    retval = vsnprintf(NULL, 0, format, argcopy);
    va_end(argcopy);
    return retval;
}

namespace Divide
{
    bool DebugBreak(const bool condition) noexcept
    {
        if (!condition)
        {
            return false;
        }
#if defined(SIGTRAP)
        raise(SIGTRAP);
#else //SIGTRAP
        raise(SIGABRT);
#endif //SIGTRAP
        return true;
    }

    void EnforceDPIScaling() noexcept
    {
        NOP();
    }

    bool GetAvailableMemory(SysInfo& info)
    {

        info._availableRamInBytes = 0u;
#if defined(IS_MACOS_BUILD)
        I32 mib[2] = { CTL_HW, HW_MEMSIZE };
        const U32 namelen = to_U32(std::size(mib));
        U64 size;
        size_t len = sizeof(size);
        if (sysctl(mib, namelen, &size, &len, NULL, 0) < 0)
        {
            perror("sysctl");
            return false;
        }
        else
        {
            info._availableRamInBytes = to_size(size);
        }
#else //IS_MACOS_BUILD
        long pages = sysconf(_SC_PHYS_PAGES);
        long page_size = sysconf(_SC_PAGESIZE);

        if (pages == -1 || page_size == -1)
        {
            return false;
        }

        info._availableRamInBytes = pages * page_size;

#endif //IS_MACOS_BUILD

        return true;
    }

    std::string GetLastErrorText() noexcept
    {
        return std::strerror(errno);
    }

    F32 PlatformDefaultDPI() noexcept
    {
#if defined(IS_MACOS_BUILD)
        return 72.f;
#else //IS_MACOS_BUILD
        return 96.f;
#endif //IS_MACOS_BUILD
    }

    void GetWindowHandle(void* window, WindowHandle& handleOut) noexcept
    {
        handleOut = {};
#if defined(IS_MACOS_BUILD)
        NSWindow* nswindow = (/*__bridge*/ NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(static_cast<SDL_Window*>(window)), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
        if (nswindow)
        {
            handleOut._handle = nswindow;
        }
#else //IS_MACOS_BUILD
        if (SDL_strcmp(SDL_GetCurrentVideoDriver(), "x11") == 0)
        {
            Display* xdisplay = (Display*)SDL_GetPointerProperty(SDL_GetWindowProperties(static_cast<SDL_Window*>(window)), SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
            Window xwindow = (Window)SDL_GetNumberProperty(SDL_GetWindowProperties(static_cast<SDL_Window*>(window)), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
            if (xdisplay && xwindow)
            {
                handleOut._displayX11 = xdisplay;
                handleOut._handleX11 = xwindow;
            }
        }
        else if (SDL_strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0)
        {
            struct wl_display* display = (struct wl_display*)SDL_GetPointerProperty(SDL_GetWindowProperties(static_cast<SDL_Window*>(window)), SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
            struct wl_surface* surface = (struct wl_surface*)SDL_GetPointerProperty(SDL_GetWindowProperties(static_cast<SDL_Window*>(window)), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
            if (display && surface)
            {
                handleOut._displayWL = display;
                handleOut._surfaceWL = surface;
            }
        }
#endif //IS_MACOS_BUILD
    }

    void SetThreadPriorityInternal(pthread_t thread, const ThreadPriority priority)
    {
        sched_param sch_params;
        int policy;
        pthread_getschedparam(thread, &policy, &sch_params);

        switch (priority) {
            default:
            case ThreadPriority::IDLE: {
                sch_params.sched_priority = 10;
            } break;
            case ThreadPriority::BELOW_NORMAL: {
                sch_params.sched_priority = 25;
            } break;
            case ThreadPriority::NORMAL: {
                sch_params.sched_priority = 50;
            } break;
            case ThreadPriority::ABOVE_NORMAL: {
                sch_params.sched_priority = 75;
            } break;
            case ThreadPriority::HIGHEST: {
                sch_params.sched_priority = 85;
            } break;
            case ThreadPriority::TIME_CRITICAL: {
                sch_params.sched_priority = 99;
            } break;
            case ThreadPriority::COUNT: 
                DIVIDE_UNEXPECTED_CALL();
                break;
        }

        if( pthread_setschedparam(thread, SCHED_FIFO, &sch_params) != 0)
        {
#if defined(IS_MACOS_BUILD)
            uint64_t threadId = 0;
            pthread_threadid_np(thread, &threadId);
#else //IS_MACOS_BUILD
            pid_t threadId = syscall(SYS_gettid);
#endif //IS_MACOS_BUILD
            Console::errorfn(LOCALE_STR("ERROR_THREAD_PRIORITY"), threadId, strerror(errno));
        }
    }

    void SetThreadPriority(const ThreadPriority priority)
    {
        SetThreadPriorityInternal(pthread_self(), priority);
    }

    void SetThreadName(const std::string_view threadName) noexcept
    {
#if defined(IS_MACOS_BUILD)
        pthread_setname_np(/*pthread_self(), */threadName.data());
#else //IS_MACOS_BUILD
        pthread_setname_np(pthread_self(), threadName.data());
#endif //IS_MACOS_BUILD
    }

    bool SetLogicalCoreLimit([[maybe_unused]] const U32 logicalCores) noexcept
    {
#if defined(IS_MACOS_BUILD)
        return false;
#else //IS_MACOS_BUILD
        cpu_set_t allowedSet;
        if (logicalCores == 0u || logicalCores > to_U32(CPU_SETSIZE) || sched_getaffinity(0, sizeof(allowedSet), &allowedSet) != 0)
        {
            return false;
        }

        cpu_set_t limitSet;
        CPU_ZERO(&limitSet);
        for (U32 i = 0u; i < logicalCores; ++i)
        {
            // Setting a CPU this process may not use succeeds and is then ignored
            if (!CPU_ISSET(i, &allowedSet))
            {
                return false;
            }
            CPU_SET(i, &limitSet);
        }
        return sched_setaffinity(0, sizeof(limitSet), &limitSet) == 0;
#endif //IS_MACOS_BUILD
    }

    namespace
    {
        [[nodiscard]] string ShellQuote(const std::string_view text)
        {
            string quoted = "'";
            for (const char c : text)
            {
                if (c == '\'')
                {
                    quoted += "'\\'";
                }
                quoted += c;
            }
            quoted += "'";
            return quoted;
        }
    }

    bool OpenFileInProgram(const std::string_view program, const std::string_view file)
    {
#if defined(IS_MACOS_BUILD)
        if (program.ends_with(".app"))
        {
            return std::system(Util::StringFormat("open -a {} {}", ShellQuote(program), ShellQuote(file)).c_str()) == 0;
        }
#endif //IS_MACOS_BUILD
        const string quotedProgram = ShellQuote(program);
        return std::system(Util::StringFormat("command -v {} >/dev/null 2>&1 && ({} {} >/dev/null 2>&1 &)", quotedProgram, quotedProgram, ShellQuote(file)).c_str()) == 0;
    }

    bool OpenFileInDefaultTextEditor(const std::string_view file)
    {
        const string quotedFile = ShellQuote(file);
#if defined(IS_MACOS_BUILD)
        return std::system(Util::StringFormat("open -t {}", quotedFile).c_str()) == 0;
#else //IS_MACOS_BUILD
        // xdg-open picks a program by the file's own type, which may not be a text editor
        return std::system(Util::StringFormat("command -v xdg-open >/dev/null 2>&1 && "
                                              "( (gtk-launch \"$(xdg-mime query default text/plain)\" {} || xdg-open {}) >/dev/null 2>&1 & )",
                                              quotedFile, quotedFile).c_str()) == 0;
#endif //IS_MACOS_BUILD
    }

    string DefaultTextEditorName()
    {
        string name;
#if defined(IS_MACOS_BUILD)
        DISABLE_NON_MSVC_WARNING_PUSH("deprecated-declarations")
        const CFURLRef program = LSCopyDefaultApplicationURLForContentType(CFSTR("public.plain-text"), kLSRolesEditor, nullptr);
        DISABLE_NON_MSVC_WARNING_POP()
        if (program != nullptr)
        {
            std::array<UInt8, 1024> path{};
            if (CFURLGetFileSystemRepresentation(program, true, path.data(), static_cast<CFIndex>(path.size())))
            {
                name = std::filesystem::path(reinterpret_cast<const char*>(path.data())).stem().c_str();
            }
            CFRelease(program);
        }
#else //IS_MACOS_BUILD
        if (FILE* output = popen("xdg-mime query default text/plain 2>/dev/null", "r"))
        {
            std::array<char, 256> desktopFile{};
            if (fgets(desktopFile.data(), to_I32(desktopFile.size()), output) != nullptr)
            {
                name = desktopFile.data();
                name = name.substr(0u, std::min(name.find(".desktop"), name.find('\n')));
            }
            pclose(output);
        }
#endif //IS_MACOS_BUILD
        return name;
    }

}; //namespace Divide

#endif //IS_MACOS_BUILD || IS_LINUX_BUILD