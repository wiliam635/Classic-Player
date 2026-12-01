#pragma once
// Diagnóstico de testes: em caso de falha de segmentação, mostra a pilha de chamadas
// como anotações do GitHub (::error::). Só em macOS e Linux.
#if defined(__APPLE__) || defined(__linux__)
#include <csignal>
#include <initializer_list>
#include <execinfo.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
namespace crashtrace {
inline void handler(int sig, siginfo_t* info, void*)
{
    {char head[200];const int h=std::snprintf(head,sizeof head,"::error::sinal %d endereco da falha %p\n",sig,info?info->si_addr:nullptr);if(h>0)(void)!write(1,head,(size_t)h);}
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
inline void install()
{
    static char alt[65536];
    stack_t st{}; st.ss_sp = alt; st.ss_size = sizeof alt; sigaltstack(&st, nullptr);
    struct sigaction sa{}; sa.sa_sigaction = handler; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&sa.sa_mask);
    for (int sig : { SIGSEGV, SIGBUS, SIGABRT }) sigaction(sig, &sa, nullptr);
}
}
#define CLASSIC_INSTALL_CRASH_TRACE() crashtrace::install()
#else
#define CLASSIC_INSTALL_CRASH_TRACE() ((void) 0)
#endif
