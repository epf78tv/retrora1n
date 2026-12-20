#include "cycles.h"
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <string.h>
#include <dlfcn.h>

extern uint64_t mach_absolute_time(void);
extern unsigned notify_get_state(int, uint64_t *);

int main(int argc, char **argv) {
    int dry = argc == 2 && !strcmp(argv[1], "--test");
    int fd = -1, token = -1;
    unsigned (*subscribe)(const char *, int *, int, int *) =
        dlsym(RTLD_DEFAULT, "notify_register_file_descriptor");
    int (*run)(const char *, char *const *) = dlsym(RTLD_DEFAULT, "execv");
    if (!subscribe || !run ||
        subscribe("com.apple.iokit.hid.displayStatus", &fd, 0, &token))
        return 1;
    uint64_t state = 0;
    if (notify_get_state(token, &state) || state > 1)
        return 2;
    Gesture g = {.on = state};
    if (dry) {
        printf("initial=%u\n", g.on);
        fflush(stdout);
    }
    uint32_t event;
    while (read(fd, &event, sizeof(event)) == sizeof(event)) {
        if (notify_get_state(token, &state) || state > 1)
            return 2;

        uint64_t tick = mach_absolute_time();
        int trigger = transition(&g, state, tick);
        if (dry) {
            printf("on=%u wakes=%u trigger=%d\n", g.on, g.wakes, trigger);
            fflush(stdout);
            if (trigger)
                return 0;
        } else if (trigger) {
            char *args[] = {"launchctl", "stop", "com.apple.backboardd", NULL};
            pid_t child = fork();
            if (child == 0) {
                run("/bin/launchctl", args);
                _exit(3);
            }
            if (child > 0)
                waitpid(child, NULL, 0);
        }
    }
    return 4;
}
