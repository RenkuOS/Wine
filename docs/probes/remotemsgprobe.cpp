/* remotemsgprobe: does a Wine window ignore the driver's own messages from another program?
 *
 * g++ -O1 -Wall remotemsgprobe.cpp -o remotemsgprobe -lbe
 *
 * winerenku.drv's windows take their driver messages (MSG_SET_FRAME 'rFrm', MSG_SET_TITLE
 * 'rTtl' and the others in dlls/winerenku.drv/be_window.cpp) only from their own team. This
 * program, a team of its own, finds the native window of a running Wine program whose title
 * contains the given text, through the scripting interface every BApplication and BWindow
 * has, and checks:
 *   - control: a scripting B_SET_PROPERTY "Frame" moves the window, so the messenger and the
 *     frame read back are right (the window is moved back after);
 *   - a 'rFrm' message moving the window by (100, 100) is ignored: the frame is unchanged;
 *   - a 'rTtl' message setting another title is ignored: the title is unchanged.
 * PASS/FAIL per check; exit status = failures. A Wine without the filter fails the last two.
 *
 *   wine notepad &   (or any program with a window)
 *   ./remotemsgprobe Notepad */

#include <Application.h>
#include <AppDefs.h>
#include <Message.h>
#include <Messenger.h>
#include <OS.h>
#include <PropertyInfo.h>
#include <Rect.h>
#include <Roster.h>
#include <String.h>

#include <stdio.h>
#include <string.h>

static int failures;

static void check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

/* B_GET_PROPERTY of a window's property, the window given by index in its application. */
static status_t get_window_property(const BMessenger &app, int32 index, const char *property, BMessage *reply)
{
    BMessage msg(B_GET_PROPERTY);
    msg.AddSpecifier(property);
    msg.AddSpecifier("Window", index);
    status_t status = app.SendMessage(&msg, reply, 1000000, 1000000);
    if (status != B_OK) return status;
    int32 error;
    if (reply->FindInt32("error", &error) == B_OK && error != B_OK) return error;
    return B_OK;
}

static bool get_frame(const BMessenger &app, int32 index, BRect *frame)
{
    BMessage reply;
    return get_window_property(app, index, "Frame", &reply) == B_OK && reply.FindRect("result", frame) == B_OK;
}

static bool get_title(const BMessenger &app, int32 index, BString *title)
{
    BMessage reply;
    return get_window_property(app, index, "Title", &reply) == B_OK && reply.FindString("result", title) == B_OK;
}

static bool set_frame(const BMessenger &app, int32 index, BRect frame)
{
    BMessage msg(B_SET_PROPERTY), reply;
    msg.AddSpecifier("Frame");
    msg.AddSpecifier("Window", index);
    msg.AddRect("data", frame);
    if (app.SendMessage(&msg, &reply, 1000000, 1000000) != B_OK) return false;
    int32 error;
    return reply.FindInt32("error", &error) != B_OK || error == B_OK;
}

/* The team and window index of the first Wine window whose title contains text. */
static bool find_window(const char *text, BMessenger *app, int32 *index, BString *title)
{
    BList teams;
    be_roster->GetAppList("application/x-vnd.wine", &teams);
    for (int32 t = 0; t < teams.CountItems(); t++)
    {
        team_id team = (team_id)(addr_t)teams.ItemAt(t);
        BMessenger messenger(NULL, team);
        for (int32 i = 0; i < 64; i++)
        {
            BString name;
            if (!get_title(messenger, i, &name)) break;
            if (name.FindFirst(text) >= 0)
            {
                *app = messenger;
                *index = i;
                *title = name;
                printf("INFO team %d window %d \"%s\"\n", (int)team, (int)i, name.String());
                return true;
            }
        }
    }
    return false;
}

int main(int argc, char **argv)
{
    BApplication application("application/x-vnd.renku-remotemsgprobe");
    BMessenger app, window;
    BString title, now;
    BRect frame, moved, got;
    int32 index;

    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <text in a Wine window's title>\n", argv[0]);
        return 2;
    }
    if (!find_window(argv[1], &app, &index, &title))
    {
        check(false, "a Wine window with that title");
        return failures;
    }

    /* The window's own messenger, for messages that are not scripting. */
    {
        BMessage reply;
        check(get_window_property(app, index, "Messenger", &reply) == B_OK &&
              reply.FindMessenger("result", &window) == B_OK && window.IsValid(),
              "the window's messenger");
    }
    check(get_frame(app, index, &frame), "the window's frame");
    printf("INFO frame %.0f,%.0f %.0fx%.0f\n", frame.left, frame.top, frame.Width() + 1, frame.Height() + 1);

    /* Control: scripting reaches the window. */
    moved = frame.OffsetByCopy(40, 40);
    check(set_frame(app, index, moved), "scripting Frame accepted");
    snooze(500000);
    check(get_frame(app, index, &got) && got == moved, "control: scripting moves the window");
    set_frame(app, index, frame);
    snooze(500000);
    check(get_frame(app, index, &got) && got == frame, "control: scripting moves it back");

    /* The driver's MSG_SET_FRAME from this team. */
    {
        BMessage msg('rFrm');
        msg.AddRect("frame", frame.OffsetByCopy(100, 100));
        check(window.SendMessage(&msg) == B_OK, "'rFrm' delivered");
        snooze(500000);
        check(get_frame(app, index, &got) && got == frame, "'rFrm' from another team ignored (frame unchanged)");
        if (got != frame) set_frame(app, index, frame);
    }

    /* The driver's MSG_SET_TITLE from this team. */
    {
        BMessage msg('rTtl');
        msg.AddString("title", "remotemsgprobe was here");
        check(window.SendMessage(&msg) == B_OK, "'rTtl' delivered");
        snooze(500000);
        check(get_title(app, index, &now) && now == title, "'rTtl' from another team ignored (title unchanged)");
    }

    printf("%d failure(s)\n", failures);
    return failures;
}
