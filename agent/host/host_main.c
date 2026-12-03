// The host agent's entry point: `boreale-link-host <dir>`. The agent's code
// names its files "sdmc:/config/boreale/…" (libnx's mount for the SD card); on
// a desktop that is a relative path, so the SD card here is a folder named
// "sdmc:" inside <dir>, which becomes the working directory. Then main.c's own
// main runs, renamed by the Makefile.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#undef main
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

void __appInit(void);
void __appExit(void);
int agent_main(int argc, char **argv);
bool fake_console_command(const char *line);

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s <dir> [<commands>]   (the console's SD card is <dir>/sdmc:; <commands>: a file of\n"
                        "`console` commands, one per line, applied before the agent starts)\n", argv[0]);
        return 2;
    }
    char init[4096] = "";
    if (argc == 3) {
        FILE *f = fopen(argv[2], "r");
        if (!f) {
            perror(argv[2]);
            return 2;
        }
        size_t n = fread(init, 1, sizeof(init) - 1, f);
        init[n] = '\0';
        fclose(f);
    }
    mkdir(argv[1], 0777);
    if (chdir(argv[1])) {
        perror(argv[1]);
        return 2;
    }
    mkdir("sdmc:", 0777);
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (char *line = strtok(init, "\n"); line; line = strtok(NULL, "\n"))
        if (*line && !fake_console_command(line)) fprintf(stderr, "not understood: %s\n", line);
    __appInit();
    return agent_main(1, argv);
}
