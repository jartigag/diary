#include "diary.h"
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int cy, cx;
time_t raw_time;
struct tm today;
struct tm curs_date;
struct tm cal_start;
struct tm cal_end;

int wait_child(pid_t pid);

void setup_cal_timeframe()
{
    raw_time = time(NULL);
    localtime_r(&raw_time, &today);
    curs_date = today;

    cal_start = today;
    cal_start.tm_year -= YEAR_RANGE;
    cal_start.tm_mon = 0;
    cal_start.tm_mday = 1;
    mktime(&cal_start);

    if (cal_start.tm_wday != 1) {
        // adjust start date to first Mon before 01.01
        cal_start.tm_year--;
        cal_start.tm_mon = 11;
        cal_start.tm_mday = 31 - cal_start.tm_wday + 2;
        mktime(&cal_start);
    }

    cal_end = today;
    cal_end.tm_year += YEAR_RANGE;
    cal_end.tm_mon = 11;
    cal_end.tm_mday = 31;
    mktime(&cal_end);
}

void draw_wdays(WINDOW* head)
{
    char** wd;
    for (wd = (char**)WEEKDAYS; *wd; wd++) {
        waddstr(head, *wd);
        waddch(head, ' ');
    }
    wrefresh(head);
}

void draw_calendar(WINDOW* number_pad, WINDOW* month_pad, char* diary_dir, size_t diary_dir_size)
{
    struct tm i = cal_start;
    char month[10];
    char epath[100];
    bool has_entry;

    while (mktime(&i) <= mktime(&cal_end)) {
        has_entry = date_has_entry(diary_dir, diary_dir_size, &i);

        if (has_entry)
            wattron(number_pad, A_BOLD);

        wprintw(number_pad, "%2i", i.tm_mday);

        if (has_entry)
            wattroff(number_pad, A_BOLD);

        waddch(number_pad, ' ');

        // print month in sidebar
        if (i.tm_mday == 1) {
            strftime(month, sizeof month, "%b", &i);
            getyx(number_pad, cy, cx);
            mvwprintw(month_pad, cy, 0, "%s ", month);
        }

        i.tm_mday++;
        mktime(&i);
    }
}

/* Update the header with the cursor date */
void update_date(WINDOW* header)
{
    char dstr[16];
    mktime(&curs_date);
    get_date_str(&curs_date, dstr, sizeof dstr);

    wclear(header);
    mvwaddstr(header, 0, 0, dstr);
    wrefresh(header);
}

bool go_to(WINDOW* calendar, WINDOW* aside, time_t date, int* cur_pad_pos)
{
    if (date < mktime(&cal_start) || date > mktime(&cal_end))
        return false;

    int diff_seconds = date - mktime(&cal_start);
    int diff_days = diff_seconds / 60 / 60 / 24;
    int diff_weeks = diff_days / 7;
    int diff_wdays = diff_days % 7;

    localtime_r(&date, &curs_date);

    getyx(calendar, cy, cx);

    // remove the STANDOUT attribute from the day we are leaving
    chtype current_attrs = mvwinch(calendar, cy, cx) & A_ATTRIBUTES;
    // leave every attr as is, but turn off STANDOUT
    current_attrs &= ~A_STANDOUT;
    mvwchgat(calendar, cy, cx, 2, current_attrs, 0, NULL);

    // add the STANDOUT attribute to the day we are entering
    chtype new_attrs =  mvwinch(calendar, diff_weeks, diff_wdays * 3) & A_ATTRIBUTES;
    new_attrs |= A_STANDOUT;
    mvwchgat(calendar, diff_weeks, diff_wdays * 3, 2, new_attrs, 0, NULL);

    if (diff_weeks < *cur_pad_pos)
        *cur_pad_pos = diff_weeks;
    if (diff_weeks > *cur_pad_pos + LINES - 2)
        *cur_pad_pos = diff_weeks - LINES + 2;
    prefresh(aside, *cur_pad_pos, 0, 1, 0, LINES - 1, ASIDE_WIDTH);
    prefresh(calendar, *cur_pad_pos, 0, 1, ASIDE_WIDTH, LINES - 1, ASIDE_WIDTH + CAL_WIDTH);

    return true;
}

/* Update window 'win' with diary entry from date 'date' */
void display_entry(char* dir, size_t dir_size, struct tm* date, WINDOW* win, int width)
{
    char buff[width];
    char path[100];
    int i = 0;

    // get entry path
    fpath(dir, dir_size, date, path, sizeof path);
    if (path == NULL) {
        fprintf(stderr, "Error while retrieving file path for diary reading");
        return;
    }

    wclear(win);

    if (access(path, F_OK) == 0) {
        // never prompt while navigating: show the entry only if
        // gpg-agent already has its passphrase cached
        int fd[2];
        if (pipe(fd) == -1)
            return;

        pid_t pid = fork();
        if (pid == 0) {
            dup2(fd[1], STDOUT_FILENO);
            close(fd[0]);
            close(fd[1]);
            if (freopen("/dev/null", "w", stderr) == NULL)
                _exit(127);
            execlp("gpg", "gpg", "--batch", "--quiet", "--pinentry-mode",
                   "error", "-d", path, (char*)NULL);
            _exit(127);
        }
        close(fd[1]);

        FILE* fp = fdopen(fd[0], "r");
        if (fp != NULL) {
            while (fgets(buff, width, fp) != NULL) {
                buff[strcspn(buff, "\r\n")] = '\0';
                mvwprintw(win, i, 0, "%s", buff);
                i++;
            }
            fclose(fp);
        } else {
            close(fd[0]);
        }

        if (pid == -1 || wait_child(pid) != 0) {
            wclear(win);
            mvwaddstr(win, 0, 0, "[encrypted: press p to unlock]");
        }
    } else {
        mvwaddstr(win, 0, 0, "[no entry: press e to write]");
    }

    wrefresh(win);
}

bool date_has_entry(char* dir, size_t dir_size, struct tm* i)
{
    char epath[100];

    // get entry path and check for existence
    fpath(dir, dir_size, i, epath, sizeof epath);

    if (epath == NULL) {
        fprintf(stderr, "Error while retrieving file path for checking entry existence");
        return false;
    }

    return (access(epath, F_OK) != -1);
}

bool is_leap(int year)
{
    // normally leap is every 4 years,
    // but is skipped every 100 years,
    // unless it is divisible by 400
    return (year % 400 == 0) || (year % 4 == 0 && year % 100 != 0);
}

void get_date_str(struct tm* date, char* date_str, size_t date_str_size)
{
    strftime(date_str, date_str_size, "%Y-%m-%d", date);
}

void fpath(char* dir, size_t dir_size, struct tm* date, char* rpath, size_t rpath_size)
{
    // check size of result path
    if (dir_size + 1 > rpath_size) {
        fprintf(stderr, "Directory path too long");
        rpath == NULL;
        return;
    }

    // add path of the diary dir to result path
    strcpy(rpath, dir);

    // check for terminating '/' in path
    if (dir[dir_size - 1] != '/') {
        // check size again to accomodate '/'
        if (dir_size + 1 > rpath_size) {
            fprintf(stderr, "Directory path too long");
            rpath == NULL;
            return;
        }
        strcat(rpath, "/");
    }

    char dstr[16];
    get_date_str(date, dstr, sizeof dstr);

    // append date to the result path
    if (strlen(rpath) + strlen(dstr) + strlen(".gpg") + 1 > rpath_size) {
        fprintf(stderr, "File path too long");
        rpath == NULL;
        return;
    }
    strcat(rpath, dstr);
    strcat(rpath, ".gpg");
}

int wait_child(pid_t pid)
{
    int status, r;
    do {
        r = waitpid(pid, &status, 0);
    } while (r == -1 && errno == EINTR);

    if (r == -1 || !WIFEXITED(status))
        return -1;
    return WEXITSTATUS(status);
}

/* Run a program in the foreground, ignoring SIGINT/SIGQUIT meanwhile */
int run(char* const argv[])
{
    void (*old_int)(int) = signal(SIGINT, SIG_IGN);
    void (*old_quit)(int) = signal(SIGQUIT, SIG_IGN);

    int ret = -1;
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGINT, old_int);
        signal(SIGQUIT, old_quit);
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid > 0)
        ret = wait_child(pid);

    signal(SIGINT, old_int);
    signal(SIGQUIT, old_quit);
    return ret;
}

int open_editor(const char* path)
{
    const char* editor = getenv("EDITOR");
    if (editor == NULL || *editor == '\0') {
        fprintf(stderr, "'EDITOR' environment variable not set\n");
        return -1;
    }

    char script[150];
    int n = snprintf(script, sizeof script, "%s \"$1\"", editor);
    if (n < 0 || (size_t)n >= sizeof script)
        return -1;

    char* argv[] = {"sh", "-c", script, "sh", (char*)path, NULL};
    return run(argv);
}

/* Decrypt 'path' into a private temp file, edit it and encrypt it back.
 * The original is only replaced if every step succeeds. */
void edit_entry(const char* path)
{
    const char* tmpdir = getenv("XDG_RUNTIME_DIR");
    if (tmpdir == NULL)
        tmpdir = "/tmp";

    char plain[200], enc[110];
    snprintf(plain, sizeof plain, "%s/diary-XXXXXX", tmpdir);
    snprintf(enc, sizeof enc, "%s.new", path);

    int fd = mkstemp(plain);
    if (fd == -1) {
        perror("mkstemp");
        return;
    }
    close(fd);

    bool exists = access(path, F_OK) == 0;
    char* dec_argv[] = {"gpg", "--quiet", "--yes", "-o", plain,
                        "-d", (char*)path, NULL};
    if (exists && run(dec_argv) != 0) {
        fprintf(stderr, "Decryption failed, entry left untouched\n");
        unlink(plain);
        sleep(2);
        return;
    }

    struct stat before, after;
    bool ok = stat(plain, &before) == 0 && open_editor(plain) == 0
              && stat(plain, &after) == 0;

    // skip unchanged entries and new empty ones
    bool changed = ok && (before.st_ino != after.st_ino
                          || before.st_size != after.st_size
                          || before.st_mtim.tv_sec != after.st_mtim.tv_sec
                          || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec);
    if (changed && (exists || after.st_size > 0)) {
        char* enc_argv[] = {"gpg", "--yes", "-o", enc, "-c", plain, NULL};
        if (run(enc_argv) != 0 || rename(enc, path) != 0) {
            unlink(enc);
            fprintf(stderr, "Encryption failed. Your text is in %s\n"
                            "Press Enter to continue\n", plain);
            getchar();
            return;
        }
    }
    unlink(plain);
}

/* Ask for the passphrase so that gpg-agent caches it */
void unlock_entry(const char* path)
{
    char* argv[] = {"gpg", "--quiet", "--yes", "-o", "/dev/null",
                    "-d", (char*)path, NULL};
    run(argv);
}

int main(int argc, char** argv) {
    char diary_dir[80];
    char* env_var;
    chtype atrs;

    // get the diary directory via environment variable or argument
    // if both are given, the argument takes precedence
    if (argc < 2) {
        // the diary directory is not specified via command line argument
        // use the environment variable if available
        env_var = getenv("DIARY_DIR");
        if (env_var == NULL) {
            fprintf(stderr, "The diary directory must be given as command line "
                            "argument or in the DIARY_DIR environment variable\n");
            return 1;
        }

        if (strlen(env_var) + 1 > sizeof diary_dir) {
            fprintf(stderr, "Diary directory path too long\n");
            return 1;
        }
        strcpy(diary_dir, env_var);
    } else {
        if (strlen(argv[1]) + 1 > sizeof diary_dir) {
            fprintf(stderr, "Diary directory path too long\n");
            return 1;
        }
        strcpy(diary_dir, argv[1]);
    }

    // check if that directory exists
    DIR* diary_dir_ptr = opendir(diary_dir);
    if (diary_dir_ptr) {
        // directory exists, continue
        closedir(diary_dir_ptr);
    } else if (errno == ENOENT) {
        fprintf(stderr, "The directory '%s' does not exist\n", diary_dir);
        return 2;
    } else {
        fprintf(stderr, "The directory '%s' could not be opened\n", diary_dir);
        return 1;
    }

    // needed by terminal pinentry programs
    char* tty = ttyname(STDIN_FILENO);
    if (tty != NULL)
        setenv("GPG_TTY", tty, 1);

    setup_cal_timeframe();

    initscr();
    raw();
    curs_set(0);

    WINDOW* header = newwin(1, COLS - CAL_WIDTH - ASIDE_WIDTH, 0, ASIDE_WIDTH + CAL_WIDTH);
    wattron(header, A_BOLD);
    update_date(header);
    WINDOW* wdays = newwin(1, 3 * 7, 0, ASIDE_WIDTH);
    draw_wdays(wdays);

    WINDOW* aside = newpad((YEAR_RANGE * 2 + 1) * 12 * MAX_MONTH_HEIGHT, ASIDE_WIDTH);
    WINDOW* cal = newpad((YEAR_RANGE * 2 + 1) * 12 * MAX_MONTH_HEIGHT, CAL_WIDTH);
    keypad(cal, TRUE);
    draw_calendar(cal, aside, diary_dir, strlen(diary_dir));

    int ch, conf_ch;
    int pad_pos = 0;
    int syear = 0, smonth = 0, sday = 0;
    struct tm new_date;
    int prev_width = COLS - ASIDE_WIDTH - CAL_WIDTH;
    int prev_height = LINES - 1;

    bool mv_valid = go_to(cal, aside, raw_time, &pad_pos);
    // mark current day
    atrs = winch(cal) & A_ATTRIBUTES;
    wchgat(cal, 2, atrs | A_UNDERLINE, 0, NULL);
    prefresh(cal, pad_pos, 0, 1, ASIDE_WIDTH, LINES - 1, ASIDE_WIDTH + CAL_WIDTH);

    WINDOW* prev = newwin(prev_height, prev_width, 1, ASIDE_WIDTH + CAL_WIDTH);
    display_entry(diary_dir, strlen(diary_dir), &today, prev, prev_width);

    do {
        ch = wgetch(cal);
        // new_date represents the desired date the user wants to go_to(),
        // which may not be a feasible date at all
        new_date = curs_date;
        char pth[100];
        char dstr[16];

        switch(ch) {
            // basic movements
            case 'j':
            case KEY_DOWN:
                new_date.tm_mday += 7;
                mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                break;
            case 'k':
            case KEY_UP:
                new_date.tm_mday -= 7;
                mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                break;
            case 'l':
            case KEY_RIGHT:
                new_date.tm_mday++;
                mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                break;
            case 'h':
            case KEY_LEFT:
                new_date.tm_mday--;
                mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                break;

            // jump to top/bottom of page
            case 'g':
                mv_valid = go_to(cal, aside, mktime(&cal_start), &pad_pos);
                break;
            case 'G':
                mv_valid = go_to(cal, aside, mktime(&cal_end), &pad_pos);
                break;

            // jump backward/forward by a month
            case 'K':
                if (new_date.tm_mday == 1)
                    new_date.tm_mon--;
                new_date.tm_mday = 1;
                mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                break;
            case 'J':
                new_date.tm_mon++;
                new_date.tm_mday = 1;
                mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                break;

            // search for specific date
            case 's':
                wclear(header);
                curs_set(2);
                mvwprintw(header, 0, 0, "Go to date [YYYY-MM-DD]: ");
                if (wscanw(header, "%4i-%2i-%2i", &syear, &smonth, &sday) == 3) {
                    // struct tm.tm_year: years since 1900
                    new_date.tm_year = syear - 1900;
                    // struct tm.tm_mon in range [0, 11]
                    new_date.tm_mon = smonth - 1;
                    new_date.tm_mday = sday;
                    mv_valid = go_to(cal, aside, mktime(&new_date), &pad_pos);
                }
                curs_set(0);
                //update_date(header);
                break;
            // today shortcut
            case 't':
                new_date = today;
                mv_valid = go_to(cal, aside, raw_time, &pad_pos);
                break;
            // delete entry
            case 'd':
            case 'x':
                if (date_has_entry(diary_dir, strlen(diary_dir), &curs_date)) {
                    // get file path of entry and delete entry
                    fpath(diary_dir, strlen(diary_dir), &curs_date, pth, sizeof pth);

                    // prepare header for confirmation dialogue
                    wclear(header);
                    curs_set(2);
                    noecho();

                    // ask for confirmation
                    get_date_str(&curs_date, dstr, sizeof dstr);
                    mvwprintw(header, 0, 0, "Delete entry '%s'? [Y/n] ", dstr);
                    bool conf = false;
                    while (!conf) {
                        conf_ch = wgetch(header);
                        if (conf_ch == 'y' || conf_ch == 'Y' || conf_ch == '\n') {
                            if (unlink(pth) != -1) {
                                // file successfully deleted, remove entry highlight
                                atrs = winch(cal) & A_ATTRIBUTES;
                                wchgat(cal, 2, atrs & ~A_BOLD, 0, NULL);
                                prefresh(cal, pad_pos, 0, 1, ASIDE_WIDTH,
                                         LINES - 1, ASIDE_WIDTH + CAL_WIDTH);
                            }
                        } else if (conf_ch == 27 || conf_ch == 'n') {
                            update_date(header);
                        }
                        break;
                    }

                    echo();
                    curs_set(0);
                }
                break;
            // edit/create a diary entry, or unlock its preview
            case 'e':
            case '\n':
            case 'p': {
                char path[100];
                fpath(diary_dir, strlen(diary_dir), &curs_date, path, sizeof path);
                if (ch == 'p' && !date_has_entry(diary_dir, strlen(diary_dir), &curs_date))
                    break;

                // leave curses so that editor and pinentry own the terminal
                def_prog_mode();
                endwin();
                if (ch == 'p')
                    unlock_entry(path);
                else
                    edit_entry(path);
                reset_prog_mode();
                clearok(curscr, TRUE);
                refresh();
                keypad(cal, TRUE);
                touchwin(wdays);
                wrefresh(wdays);

                // mark newly created entry
                if (date_has_entry(diary_dir, strlen(diary_dir), &curs_date)) {
                    atrs = winch(cal) & A_ATTRIBUTES;
                    wchgat(cal, 2, atrs | A_BOLD, 0, NULL);
                }
                prefresh(aside, pad_pos, 0, 1, 0, LINES - 1, ASIDE_WIDTH);
                prefresh(cal, pad_pos, 0, 1, ASIDE_WIDTH,
                         LINES - 1, ASIDE_WIDTH + CAL_WIDTH);
                mv_valid = true;
                break;
            }
        }

        if (mv_valid) {
            update_date(header);

            // adjust prev width (if terminal was resized in the mean time)
            prev_width = COLS - ASIDE_WIDTH - CAL_WIDTH;
            wresize(prev, prev_height, prev_width);

            // read the diary
            display_entry(diary_dir, strlen(diary_dir), &curs_date, prev, prev_width);
        }
    } while (ch != 'q');

    endwin();
    system("clear");
    return 0;
}
