#pragma once
// Diagnóstico de testes: em caso de falha de segmentação, mostra a pilha de chamadas
// como anotações do GitHub (::error::). Só em macOS e Linux.
#if defined(__APPLE__) || defined(__linux__)
#include <csignal>
#include <execinfo.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
namespace crashtrace {
inline void handler(int sig)
{
    void* frames[40];
    const int count = backtrace(frames, 40);
    char** names = backtrace_symbols(frames, count);
    char line[400];
    for (int i = 0; i < count; ++i) {
        const int n = std::snprintf(line, sizeof line, "::error::sinal %d pilha %d %s\n", sig, i, names ? names[i] : "?");
        if (n > 0) (void) !write(1, line, (size_t) n);
    }
    _exit(139);
}
inline void install() { std::signal(SIGSEGV, handler); std::signal(SIGBUS, handler); std::signal(SIGABRT, handler); }
}
#define CLASSIC_INSTALL_CRASH_TRACE() crashtrace::install()
#else
#define CLASSIC_INSTALL_CRASH_TRACE() ((void) 0)
#endif
