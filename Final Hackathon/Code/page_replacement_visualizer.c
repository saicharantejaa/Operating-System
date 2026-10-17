/*
 * Virtual Memory Page Replacement Visualizer
 * Course : Operating Systems and Systems Programming (25CS2104E)
 * Unit   : CO-4  Memory Management - Virtual Memory, Page Faults, Demand Paging
 *
 * Algorithms : FIFO, LRU, Optimal (Belady's MIN), Clock (Second Chance)
 * Features   : step-by-step trace, frame-table visualization, hit/fault
 *              statistics, side-by-side comparison with bar chart,
 *              Belady's anomaly demo for FIFO.
 *
 * Compile : gcc -Wall -o pr_visualizer page_replacement_visualizer.c
 * Run     : ./pr_visualizer
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_REFS    100
#define MAX_FRAMES  10
#define EMPTY       (-1)
#define COLS_PER_ROW 15          /* columns shown per table block */

/* ANSI colours (set USE_COLOR to 0 if your terminal does not support them) */
#define USE_COLOR 1
#if USE_COLOR
  #define C_RESET  "\x1b[0m"
  #define C_RED    "\x1b[1;31m"
  #define C_GREEN  "\x1b[1;32m"
  #define C_YELLOW "\x1b[1;33m"
  #define C_CYAN   "\x1b[1;36m"
  #define C_BOLD   "\x1b[1m"
#else
  #define C_RESET  ""
  #define C_RED    ""
  #define C_GREEN  ""
  #define C_YELLOW ""
  #define C_CYAN   ""
  #define C_BOLD   ""
#endif

enum { FIFO = 0, LRU, OPT, CLOCK, NUM_ALGOS };
static const char *algo_name[NUM_ALGOS] = {
    "FIFO", "LRU", "Optimal", "Clock (Second Chance)"
};

typedef struct {
    int hits;
    int faults;
} Result;

/* Data recorded while a simulation runs, used for visualization */
typedef struct {
    int snap[MAX_REFS][MAX_FRAMES]; /* frame contents after each reference   */
    int fault[MAX_REFS];            /* 1 = page fault, 0 = hit               */
    int victim[MAX_REFS];           /* evicted page (EMPTY if none)          */
    int refbit[MAX_REFS][MAX_FRAMES]; /* clock only: reference bits          */
} Trace;

static int refs[MAX_REFS];
static int n_refs   = 0;
static int n_frames = 3;

/* ------------------------------------------------------------------ */
/* Input helpers                                                       */
/* ------------------------------------------------------------------ */
static int read_int(const char *prompt, int lo, int hi)
{
    char buf[128];
    int v;
    for (;;) {
        printf("%s", prompt);
        if (!fgets(buf, sizeof buf, stdin)) exit(0);
        if (sscanf(buf, "%d", &v) == 1 && v >= lo && v <= hi) return v;
        printf("  Please enter a number between %d and %d.\n", lo, hi);
    }
}

static void pause_enter(void)
{
    char buf[16];
    printf("\nPress Enter to continue...");
    if (!fgets(buf, sizeof buf, stdin)) exit(0);
}

static void set_frames(void)
{
    n_frames = read_int("Number of frames (1-10): ", 1, MAX_FRAMES);
}

static void input_refs_manual(void)
{
    char line[1024];
    char *tok;
    int count = 0;

    printf("Enter the page reference string (space separated, pages 0-99,\n"
           "max %d entries), e.g.  7 0 1 2 0 3 0 4 2 3 0 3 2\n> ", MAX_REFS);
    if (!fgets(line, sizeof line, stdin)) exit(0);

    for (tok = strtok(line, " ,\t\n"); tok && count < MAX_REFS;
         tok = strtok(NULL, " ,\t\n")) {
        int v = atoi(tok);
        if (v < 0 || v > 99) {
            printf("  Ignoring invalid page '%s'\n", tok);
            continue;
        }
        refs[count++] = v;
    }
    if (count == 0) {
        printf("  No valid pages entered. Keeping previous string.\n");
        return;
    }
    n_refs = count;
}

static void input_refs_random(void)
{
    int len   = read_int("Length of reference string (1-100): ", 1, MAX_REFS);
    int range = read_int("Number of distinct pages (2-20): ", 2, 20);
    int i;
    srand((unsigned)time(NULL));
    for (i = 0; i < len; i++) refs[i] = rand() % range;
    n_refs = len;
}

static void input_refs_sample(void)
{
    /* Classic textbook string (Silberschatz) */
    static const int s[] = {7,0,1,2,0,3,0,4,2,3,0,3,2,1,2,0,1,7,0,1};
    n_refs = (int)(sizeof s / sizeof s[0]);
    memcpy(refs, s, sizeof s);
}

static void show_refs(void)
{
    int i;
    printf(C_CYAN "Reference string (%d refs): " C_RESET, n_refs);
    for (i = 0; i < n_refs; i++) printf("%d ", refs[i]);
    printf("\n" C_CYAN "Frames: " C_RESET "%d\n", n_frames);
}

/* ------------------------------------------------------------------ */
/* Simulation core                                                     */
/* ------------------------------------------------------------------ */
static int find_page(const int *frames, int nf, int page)
{
    int i;
    for (i = 0; i < nf; i++)
        if (frames[i] == page) return i;
    return -1;
}

static int next_use(int start, int page)
{
    int j;
    for (j = start; j < n_refs; j++)
        if (refs[j] == page) return j;
    return n_refs + 1;              /* never used again */
}

static Result simulate(int algo, int nf, Trace *t)
{
    int frames[MAX_FRAMES];
    int loaded_at[MAX_FRAMES];      /* FIFO order stamp   */
    int last_used[MAX_FRAMES];      /* LRU time stamp     */
    int refbit[MAX_FRAMES];         /* Clock reference    */
    int hand = 0;                   /* Clock hand         */
    int i, f;
    Result r = {0, 0};

    for (f = 0; f < nf; f++) {
        frames[f] = EMPTY;
        loaded_at[f] = last_used[f] = refbit[f] = 0;
    }

    for (i = 0; i < n_refs; i++) {
        int page = refs[i];
        int idx  = find_page(frames, nf, page);

        t->victim[i] = EMPTY;

        if (idx >= 0) {                         /* ---------- HIT ---------- */
            r.hits++;
            t->fault[i] = 0;
            last_used[idx] = i;
            refbit[idx] = 1;
        } else {                                /* --------- FAULT --------- */
            int slot = -1;
            r.faults++;
            t->fault[i] = 1;

            /* a free frame is always used first (except Clock, handled below) */
            if (algo != CLOCK) {
                for (f = 0; f < nf; f++)
                    if (frames[f] == EMPTY) { slot = f; break; }
            }

            if (slot < 0) {
                switch (algo) {
                case FIFO: {
                    int oldest = 0;
                    for (f = 1; f < nf; f++)
                        if (loaded_at[f] < loaded_at[oldest]) oldest = f;
                    slot = oldest;
                    break;
                }
                case LRU: {
                    int lru = 0;
                    for (f = 1; f < nf; f++)
                        if (last_used[f] < last_used[lru]) lru = f;
                    slot = lru;
                    break;
                }
                case OPT: {
                    int far = -1, best = 0;
                    for (f = 0; f < nf; f++) {
                        int nu = next_use(i + 1, frames[f]);
                        if (nu > far) { far = nu; best = f; }
                    }
                    slot = best;
                    break;
                }
                case CLOCK:
                    for (;;) {
                        if (frames[hand] == EMPTY || refbit[hand] == 0) {
                            slot = hand;
                            hand = (hand + 1) % nf;
                            break;
                        }
                        refbit[hand] = 0;       /* second chance */
                        hand = (hand + 1) % nf;
                    }
                    break;
                }
                t->victim[i] = frames[slot];
            }

            frames[slot]    = page;
            loaded_at[slot] = i;
            last_used[slot] = i;
            refbit[slot]    = 1;
        }

        for (f = 0; f < nf; f++) {
            t->snap[i][f]   = frames[f];
            t->refbit[i][f] = refbit[f];
        }
    }
    return r;
}

/* ------------------------------------------------------------------ */
/* Visualization                                                       */
/* ------------------------------------------------------------------ */
static void print_trace_log(int algo, const Trace *t)
{
    int i, f;
    printf("\n" C_BOLD "Step-by-step trace: %s" C_RESET "\n", algo_name[algo]);
    printf("------------------------------------------------------------\n");
    for (i = 0; i < n_refs; i++) {
        printf("Step %2d | page %2d | ", i + 1, refs[i]);
        if (t->fault[i]) {
            printf(C_RED "FAULT" C_RESET);
            if (t->victim[i] != EMPTY)
                printf(" (evict page %d)", t->victim[i]);
            else
                printf(" (free frame)   ");
        } else {
            printf(C_GREEN "HIT  " C_RESET "                ");
        }
        printf(" | frames: [");
        for (f = 0; f < n_frames; f++) {
            if (t->snap[i][f] == EMPTY) printf(" - ");
            else printf("%2d ", t->snap[i][f]);
        }
        printf("]");
        if (algo == CLOCK) {
            printf("  ref-bits: ");
            for (f = 0; f < n_frames; f++) printf("%d", t->refbit[i][f]);
        }
        printf("\n");
    }
}

static void print_table(int algo, const Trace *t, Result r)
{
    int start, i, f;

    printf("\n" C_BOLD "=== %s  (frames = %d) ===" C_RESET "\n",
           algo_name[algo], n_frames);

    for (start = 0; start < n_refs; start += COLS_PER_ROW) {
        int end = start + COLS_PER_ROW;
        if (end > n_refs) end = n_refs;

        printf("\nRef    |");
        for (i = start; i < end; i++) printf(" %2d |", refs[i]);
        printf("\n-------+");
        for (i = start; i < end; i++) printf("----+");
        printf("\n");

        for (f = 0; f < n_frames; f++) {
            printf("Frame %d|", f + 1);
            for (i = start; i < end; i++) {
                int v = t->snap[i][f];
                if (v == EMPTY)
                    printf("  - |");
                else if (t->fault[i] && v == refs[i])
                    printf(C_YELLOW " %2d " C_RESET "|", v);   /* newly loaded */
                else
                    printf(" %2d |", v);
            }
            printf("\n");
        }

        printf("-------+");
        for (i = start; i < end; i++) printf("----+");
        printf("\nResult |");
        for (i = start; i < end; i++) {
            if (t->fault[i]) printf(C_RED " F  " C_RESET "|");
            else             printf(C_GREEN " H  " C_RESET "|");
        }
        printf("\n");
    }

    printf("\nTotal references : %d\n", n_refs);
    printf("Page hits        : " C_GREEN "%d" C_RESET "\n", r.hits);
    printf("Page faults      : " C_RED "%d" C_RESET "\n", r.faults);
    printf("Hit ratio        : %.2f%%\n", 100.0 * r.hits   / n_refs);
    printf("Fault ratio      : %.2f%%\n", 100.0 * r.faults / n_refs);
    printf("(Yellow = page just loaded, F = fault, H = hit)\n");
}

static void run_single(int algo, int with_log)
{
    static Trace t;
    Result r;
    if (n_refs == 0) { printf("Set a reference string first.\n"); return; }
    r = simulate(algo, n_frames, &t);
    if (with_log) print_trace_log(algo, &t);
    print_table(algo, &t, r);
}

static void bar(int value, int max)
{
    int len = (max > 0) ? (value * 40) / max : 0;
    int i;
    for (i = 0; i < len; i++) putchar('#');
}

static void compare_all(void)
{
    static Trace t;
    Result r[NUM_ALGOS];
    int a, max = 1, best = 0;

    if (n_refs == 0) { printf("Set a reference string first.\n"); return; }

    for (a = 0; a < NUM_ALGOS; a++) {
        r[a] = simulate(a, n_frames, &t);
        if (r[a].faults > max) max = r[a].faults;
        if (r[a].faults < r[best].faults) best = a;
    }

    printf("\n" C_BOLD "=== Algorithm comparison (frames = %d, refs = %d) ==="
           C_RESET "\n\n", n_frames, n_refs);
    printf("%-24s %6s %7s %9s\n", "Algorithm", "Hits", "Faults", "Hit %");
    printf("---------------------------------------------------\n");
    for (a = 0; a < NUM_ALGOS; a++)
        printf("%-24s %6d %7d %8.2f%%\n", algo_name[a], r[a].hits,
               r[a].faults, 100.0 * r[a].hits / n_refs);

    printf("\nPage faults (shorter bar = better):\n");
    for (a = 0; a < NUM_ALGOS; a++) {
        printf("%-24s |" C_CYAN, algo_name[a]);
        bar(r[a].faults, max);
        printf(C_RESET " %d\n", r[a].faults);
    }
    printf("\nFewest faults: " C_GREEN "%s" C_RESET " (%d faults)\n",
           algo_name[best], r[best].faults);
    printf("Note: Optimal needs future knowledge, so it is a theoretical\n"
           "lower bound used to judge practical algorithms.\n");
}

static void belady_demo(void)
{
    static const int s[] = {1,2,3,4,1,2,5,1,2,3,4,5};
    static Trace t;
    int saved_refs[MAX_REFS], saved_n = n_refs, saved_f = n_frames;
    Result r3, r4;

    memcpy(saved_refs, refs, sizeof refs);
    n_refs = (int)(sizeof s / sizeof s[0]);
    memcpy(refs, s, sizeof s);

    r3 = simulate(FIFO, 3, &t);
    r4 = simulate(FIFO, 4, &t);

    printf("\n" C_BOLD "=== Belady's Anomaly demo (FIFO) ===" C_RESET "\n");
    printf("Reference string: 1 2 3 4 1 2 5 1 2 3 4 5\n");
    printf("FIFO with 3 frames : %d faults\n", r3.faults);
    printf("FIFO with 4 frames : %d faults\n", r4.faults);
    if (r4.faults > r3.faults)
        printf(C_RED "More frames caused MORE faults - that is Belady's anomaly."
               C_RESET "\n");
    printf("LRU and Optimal are stack algorithms and never show this anomaly.\n");

    n_frames = 3;
    printf("\nTrace for 3 frames:");
    run_single(FIFO, 0);
    n_frames = 4;
    printf("\nTrace for 4 frames:");
    run_single(FIFO, 0);

    memcpy(refs, saved_refs, sizeof refs);
    n_refs   = saved_n;
    n_frames = saved_f;
}

static void frame_sweep(void)
{
    static Trace t;
    int nf, a;
    if (n_refs == 0) { printf("Set a reference string first.\n"); return; }

    printf("\n" C_BOLD "=== Faults vs. number of frames ===" C_RESET "\n");
    printf("Frames |");
    for (a = 0; a < NUM_ALGOS; a++) printf(" %-8.8s |", algo_name[a]);
    printf("\n-------+");
    for (a = 0; a < NUM_ALGOS; a++) printf("----------+");
    printf("\n");
    for (nf = 1; nf <= MAX_FRAMES; nf++) {
        printf("  %2d   |", nf);
        for (a = 0; a < NUM_ALGOS; a++)
            printf(" %8d |", simulate(a, nf, &t).faults);
        printf("\n");
    }
}

/* ------------------------------------------------------------------ */
/* Menu                                                                */
/* ------------------------------------------------------------------ */
static void print_menu(void)
{
    printf("\n" C_BOLD
           "==========================================================\n"
           "      VIRTUAL MEMORY PAGE REPLACEMENT VISUALIZER\n"
           "==========================================================\n"
           C_RESET);
    show_refs();
    printf("\n"
           " 1. Enter reference string manually\n"
           " 2. Generate random reference string\n"
           " 3. Load sample string (textbook example)\n"
           " 4. Change number of frames\n"
           " 5. Run FIFO\n"
           " 6. Run LRU\n"
           " 7. Run Optimal\n"
           " 8. Run Clock (Second Chance)\n"
           " 9. Compare all algorithms\n"
           "10. Faults vs. frames sweep\n"
           "11. Belady's anomaly demo\n"
           " 0. Exit\n");
}

int main(void)
{
    int choice;
    input_refs_sample();                /* sensible default */

    for (;;) {
        print_menu();
        choice = read_int("Choice: ", 0, 11);
        switch (choice) {
        case 1:  input_refs_manual();            break;
        case 2:  input_refs_random();            break;
        case 3:  input_refs_sample();            break;
        case 4:  set_frames();                   break;
        case 5:  run_single(FIFO,  1); pause_enter(); break;
        case 6:  run_single(LRU,   1); pause_enter(); break;
        case 7:  run_single(OPT,   1); pause_enter(); break;
        case 8:  run_single(CLOCK, 1); pause_enter(); break;
        case 9:  compare_all();        pause_enter(); break;
        case 10: frame_sweep();        pause_enter(); break;
        case 11: belady_demo();        pause_enter(); break;
        case 0:  printf("Goodbye!\n"); return 0;
        }
    }
}
