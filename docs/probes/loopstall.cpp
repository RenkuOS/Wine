/* loopstall: stalls a window's looper thread when the program piped into it asks.
 *
 * Native RenkuOS program: g++ -O1 -Wall loopstall.cpp -o loopstall
 * Reads lines from stdin and passes every one through to stdout; a line
 *     STALL <ms> <file> <title...>
 * also suspends the thread of the window with that title in another team, creates <file>,
 * and <ms> milliseconds later resumes the thread and deletes <file>. The program that asked
 * waits for <file> to appear and to go again, so it knows when the stall begins and ends.
 *
 * A BWindow's thread is named "w>" followed by its title (BWindow::_SetName,
 * src/kits/interface/Window.cpp). suspend_thread() sends SIGSTOP to that one thread
 * (thread_suspend_thread, src/system/kernel/thread.cpp), which stops that thread only, not its
 * team (handle_signals, src/system/kernel/signal.cpp); a looper waiting on its port goes back
 * to waiting when it resumes (BLooper::ReadRawFromPort retries on B_INTERRUPTED). Other threads
 * of the team keep running, and messages to the window queue up on its port, as with a
 * looper stuck in a slow handler.
 *
 * Used by vkstallprobe.exe:
 *     wine vkstallprobe.exe --screen | ./loopstall | ./screencheck
 * At the end of its input it waits until every stalled thread has been resumed. */

#include <OS.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct stall
{
    thread_id thread;
    bigtime_t length;
    char file[B_PATH_NAME_LENGTH];
};

static int32 resume_later(void *data)
{
    struct stall *s = (struct stall *)data;

    snooze(s->length);
    resume_thread(s->thread);
    unlink(s->file);
    printf("INFO  loopstall: thread %d resumed\n", (int)s->thread);
    fflush(stdout);
    free(s);
    return 0;
}

/* The thread named name in any team but this one, or an error. */
static thread_id find_thread_named(const char *name)
{
    thread_info self, info;
    team_info team;
    int32 team_cookie = 0, thread_cookie;

    get_thread_info(find_thread(NULL), &self);
    while (get_next_team_info(&team_cookie, &team) == B_OK)
    {
        if (team.team == self.team) continue;
        thread_cookie = 0;
        while (get_next_thread_info(team.team, &thread_cookie, &info) == B_OK)
            if (!strcmp(info.name, name)) return info.thread;
    }
    return B_NAME_NOT_FOUND;
}

int main(void)
{
    thread_id resumers[64];
    int count = 0;
    char line[512];

    while (fgets(line, sizeof(line), stdin))
    {
        char name[B_OS_NAME_LENGTH], file[B_PATH_NAME_LENGTH];
        int ms, n = 0;

        fputs(line, stdout);
        fflush(stdout);
        if (sscanf(line, "STALL %d %1023s %n", &ms, file, &n) != 2 || !n) continue;

        line[strcspn(line, "\r\n")] = 0;  /* a Windows program's lines end in CR LF */
        strcpy(name, "w>");
        strlcat(name, line + n, sizeof(name));

        /* The window may have been made just now. */
        thread_id thread = B_NAME_NOT_FOUND;
        for (int tries = 0; tries < 30 && (thread = find_thread_named(name)) < 0; tries++) snooze(100000);
        if (thread < 0 || count == 64)
        {
            printf("FAIL  loopstall: no thread \"%s\"\n", name);
            fflush(stdout);
            continue;
        }
        if (suspend_thread(thread) != B_OK)
        {
            printf("FAIL  loopstall: suspend_thread(%d)\n", (int)thread);
            fflush(stdout);
            continue;
        }

        struct stall *s = (struct stall *)calloc(1, sizeof(*s));
        s->thread = thread;
        s->length = (bigtime_t)ms * 1000;
        strlcpy(s->file, file, sizeof(s->file));
        FILE *f = fopen(file, "w");
        if (f) fclose(f);
        printf("INFO  loopstall: thread %d \"%s\" suspended for %d ms\n", (int)thread, name, ms);
        fflush(stdout);
        resumers[count] = spawn_thread(resume_later, "resume", B_NORMAL_PRIORITY, s);
        resume_thread(resumers[count++]);
    }

    for (int i = 0; i < count; i++)
    {
        status_t status;
        wait_for_thread(resumers[i], &status);
    }
    return 0;
}
