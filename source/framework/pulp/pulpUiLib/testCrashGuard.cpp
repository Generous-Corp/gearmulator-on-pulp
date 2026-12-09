// Test-only crash guard. This object is linked through gmPulpTestGuard and is
// never part of a product target.

#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <unistd.h>

namespace
{
    constexpr size_t kProgramNameSize = 256;
    alignas(16) unsigned char g_signalStack[64 * 1024];
    char g_programName[kProgramNameSize] = "pulp-test";

    const char *signalName(int signal)
    {
        switch (signal)
        {
            case SIGABRT: return "SIGABRT";
            case SIGSEGV: return "SIGSEGV";
            case SIGBUS:  return "SIGBUS";
            case SIGILL:  return "SIGILL";
            case SIGFPE:  return "SIGFPE";
            case SIGTRAP: return "SIGTRAP";
            default:      return "SIGNAL";
        }
    }

    size_t append(char *out, size_t at, const char *text)
    {
        while (*text != '\0' && at + 1 < 384)
            out[at++] = *text++;
        return at;
    }

    void crashHandler(int signal)
    {
        char message[384];
        size_t at = 0;
        at = append(message, at, "TEST CRASHED: ");
        at = append(message, at, signalName(signal));
        at = append(message, at, " in ");
        at = append(message, at, g_programName);
        if (at + 1 < sizeof(message))
            message[at++] = '\n';
        (void) write(STDERR_FILENO, message, at);
        _exit(128 + signal);
    }

    void installCrashGuard()
    {
        if (const char *allow = std::getenv("GM_TEST_ALLOW_CRASH_REPORT"); allow != nullptr && std::strcmp(allow, "1") == 0)
            return;

#if defined(__APPLE__)
        if (const char *name = getprogname(); name != nullptr)
        {
            std::strncpy(g_programName, name, sizeof(g_programName) - 1);
            g_programName[sizeof(g_programName) - 1] = '\0';
        }
        stack_t stack{};
        stack.ss_sp = g_signalStack;
        stack.ss_size = sizeof(g_signalStack);
        if (sigaltstack(&stack, nullptr) != 0)
            return;
        constexpr int signals[] = { SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP };
        for (const int signal : signals)
        {
            struct sigaction action{};
            sigemptyset(&action.sa_mask);
            action.sa_sigaction = [](int signal, siginfo_t *, void *) { crashHandler(signal); };
            action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
            (void) sigaction(signal, &action, nullptr);
        }
#endif
    }

    struct InstallCrashGuard
    {
        InstallCrashGuard() { installCrashGuard(); }
    };
    const InstallCrashGuard g_installCrashGuard;
}
