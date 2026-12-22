/* SPDX-License-Identifier: GPL-3.0-or-later
 * A small parent avoids charging the Python driver's fork footprint to the
 * configuration loader. Usage: monitor output-file command [arguments...]. */
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    pid_t child = fork();
    if (child < 0) return 2;
    if (child == 0) {
        execvp(argv[2], argv + 2);
        _exit(127);
    }
    struct rusage usage;
    int status;
    while (wait4(child, &status, 0, &usage) < 0) {
        if (errno != EINTR) return 2;
    }
    FILE *out = fopen(argv[1], "w");
    if (!out) return 2;
    int failed = fprintf(out, "%ld\n", usage.ru_maxrss) < 0;
    if (fclose(out)) failed = 1;
    if (failed) return 2;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
