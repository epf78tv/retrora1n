#include <dlfcn.h>
#include <signal.h>
#include <unistd.h>

static void timeout(int sig) {
    (void)sig;
    _exit(75);
}

int main(void) {
    void *framework = dlopen("/System/Library/PrivateFrameworks/"
                             "SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
    if (!framework)
        return 69;
    unsigned (*server)(void) = dlsym(framework, "SBSSpringBoardServerPort");
    int (*orientation)(unsigned, int *) = dlsym(framework, "SBGetInterfaceOrientation");
    if (!server || !orientation)
        return 69;
    unsigned port = server();
    if (!port || signal(SIGALRM, timeout) == SIG_ERR)
        return 69;
    int value = 0;
    alarm(5);
    int result = orientation(port, &value);
    alarm(0);
    return result == 0 ? 0 : 69;
}
