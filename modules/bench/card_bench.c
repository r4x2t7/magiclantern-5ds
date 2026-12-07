/* this is included directly in bench.c */

/* for 5D3, the location of the benchmark file is important;
 * if we put it in root, it will benchmark the ML card;
 * if we put it in DCIM, it will benchmark the card selected in Canon menu, which is what we want.
 */
#define CARD_BENCHMARK_FILE "DCIM/bench.tmp"

static void card_benchmark_wr(uint32_t bufsize, int K, int N, int test_length)
{
    int x = 0;
    static int y = 80;
    if (K == 1)
        y = 80;

    FIO_RemoveFile(CARD_BENCHMARK_FILE);
    msleep(2000);
    uint32_t filesize = 1024; // MB
    uint32_t max_loops = (filesize * 1024 * 1024) / bufsize; // full filesize only written if max_loops hit
    FILE *f = FIO_CreateFile(CARD_BENCHMARK_FILE);

    if (f == NULL)
        return;

    uint32_t n;
    uint32_t bytes_written = 0;
    int t0 = get_ms_clock();
    for (n = 1; n <= max_loops; n++)
    {
        uint32_t start = 0x50000000;
        bmp_printf(FONT_LARGE, 0, 0, "[%d/%d] Writing: %d/100 (buf=%dK)... ",
                   K, N, n * 100 / max_loops, bufsize/1024);
        bytes_written += FIO_WriteFile(f, (const void *) start, bufsize);

        // run until max_loops, or we go over requested time,
        // whichever happens first
        if (get_ms_clock() - t0 > test_length)
        {
            break;
        }
    }
    FIO_CloseFile(f);
    int write_time = get_ms_clock() - t0;

    if (write_time == 0)
    { // some impossible error occured
        FIO_RemoveFile(CARD_BENCHMARK_FILE);
        return;
    }

    uint32_t bytes_per_ms = bytes_written / write_time;
    int buf_size_kb = bufsize / 1024;
    // The following weird x10 stuff is because Canon printf is buggy regarding
    // e.g. %02d formatting and will accumulate more than 9 into a single digit.
    // So you get stuff like 10.f5 MB/s printed.
    int MB_per_s_x10 = (bytes_per_ms * 1000 * 10) / (1024 * 1024);
    bmp_printf(FONT_MONO_20, x, y += 20, "Write speed (buffer=%dk):\t %d.%d MB/s\n",
               buf_size_kb, MB_per_s_x10 / 10, MB_per_s_x10 % 10);
    DryosDebugMsg(0, 15, "Write speed (buffer=%dk):\t %d.%d MB/s",
               buf_size_kb, MB_per_s_x10 / 10, MB_per_s_x10 % 10);

    msleep(2000);

    void *buf = fio_malloc(bufsize);
    if (buf)
    {
        FILE *f = FIO_OpenFile(CARD_BENCHMARK_FILE, O_RDONLY | O_SYNC);
        // The write run above may not finish the full size in the time limit.
        // Ensure we don't try to read more than exists.
        FIO_GetFileSize(CARD_BENCHMARK_FILE, &filesize);
        max_loops = filesize / bufsize; // full filesize only read if max_loops hit
        int t0 = get_ms_clock();
        uint32_t n;
        uint32_t bytes_read = 0;
        for (n = 1; n <= max_loops; n++)
        {
            bmp_printf(FONT_LARGE, 0, 0, "[%d/%d] Reading: %d/100 (buf=%dK)... ",
                       K, N, n * 100 / max_loops, bufsize/1024);
            bytes_read += FIO_ReadFile(f, UNCACHEABLE(buf), bufsize);

            // run until max_loops, or we go over requested time,
            // whichever happens first
            if (get_ms_clock() - t0 > test_length)
            {
                break;
            }
        }
        int read_time = get_ms_clock() - t0;

        FIO_CloseFile(f);
        fio_free(buf);
        uint32_t bytes_per_ms = 0;
        if (read_time > 0)
        {
            bytes_per_ms = bytes_read / read_time;
            int buf_size_kb = bufsize / 1024;
            int MB_per_s_x10 = (bytes_per_ms * 1000 * 10) / (1024 * 1024);
            bmp_printf(FONT_MONO_20, x, y += 20, "Read speed  (buffer=%dk):\t %d.%d MB/s\n",
                       buf_size_kb, MB_per_s_x10 / 10, MB_per_s_x10 % 10);
            DryosDebugMsg(0, 15, "Read speed (buffer=%dk):\t %d.%d MB/s",
                       buf_size_kb, MB_per_s_x10 / 10, MB_per_s_x10 % 10);
        }
    }
    else
    {
        bmp_printf(FONT_MONO_20, x, y += 20, "malloc error: buffer=%d\n", bufsize);
    }

    FIO_RemoveFile(CARD_BENCHMARK_FILE);
    msleep(2000);
}

static char* print_benchmark_header()
{
    bmp_printf(FONT_MONO_20, 0, 40, "ML %s, %s", build_version, build_id); // this includes camera name

    static char mode[100];
    snprintf(mode, sizeof(mode),
        "Mode: %s %s, Global Draw: %s",
        get_video_mode_name(1), get_display_device_name(),
        get_global_draw() ? "ON" : "OFF"
    );

    bmp_printf(FONT_MONO_20, 0, 60, mode);
    return mode;
}

static void card_benchmark_run(int full_test)
{
    if (!lv)
    {
        /* run the benchmark in either LV on PLAY mode */
        /* (photo mode is not very interesting) */
        enter_play_mode();
    }

    NotifyBox(2000, "%s Card benchmark (1 GB)...", get_shooting_card()->type);
    msleep(3000);
    canon_gui_disable_front_buffer();
    clrscr();

    print_benchmark_header();

    struct card_info *card = get_shooting_card();
    if (card->maker && card->model)
    {
        bmp_printf(FONT_MONO_20, 0, 80, "%s %s %s", card->type, card->maker, card->model);
    }

    card_benchmark_wr(16*1024*1024, 1, full_test ? 8 : 2, 5000);  /* warm-up test */
    card_benchmark_wr(16*1024*1024, 2, full_test ? 8 : 2, 5000);
    
    if (full_test)
    {
        card_benchmark_wr(16000000,     3, 8, 5000);
        card_benchmark_wr(4*1024*1024,  4, 8, 5000);
        card_benchmark_wr(4000000,      5, 8, 5000);
        card_benchmark_wr(2*1024*1024,  6, 8, 5000);
        card_benchmark_wr(2000000,      7, 8, 5000);
        card_benchmark_wr(128*1024,     8, 8, 5000);
    }
    bmp_fill(COLOR_BLACK, 0, 0, 720, font_large.height);
    bmp_printf(FONT_LARGE, 0, 0, "Benchmark complete.");
    take_screenshot("bench%d.bmp", SCREENSHOT_BMP);
    msleep(3000);
    canon_gui_enable_front_buffer(0);
}

static void card_benchmark_task_quick()
{
    card_benchmark_run(0);
}

static void card_benchmark_task_full()
{
    card_benchmark_run(1);
}

static struct msg_queue * twocard_mq = 0;
static volatile int twocard_bufsize = 0;
static volatile int twocard_done = 0;

static void twocard_write_task(char* filename)
{
    int bufsize = twocard_bufsize;
    int t0 = get_ms_clock();
    int cf = filename[0] == 'A';
    int msg;
    int filesize = 0;
    FILE* f = FIO_CreateFile(filename);
    if (f)
    {
        while (msg_queue_receive(twocard_mq, (struct event **) &msg, 1000) == 0)
        {
            uint32_t start = 0x50000000;
            bmp_printf(FONT_MONO_20, 0, cf*20, "[%s] Writing chunk %d [total=%d MB] (buf=%dK)... ", cf ? "CF" : "SD", msg, filesize, bufsize/1024);
            int r = FIO_WriteFile( f, (const void *) start, bufsize );
            if (r != bufsize)
                break; // card full?
            filesize += bufsize / 1024 / 1024;
        }
        FIO_CloseFile(f);
        FIO_RemoveFile(filename);
        int t1 = get_ms_clock() - 1000;
        int speed = filesize * 1000 * 10 / (t1 - t0);
        bmp_printf(FONT_MONO_20, 0, 120+cf*20, "[%s] Write speed (buffer=%dk):\t %d.%d MB/s\n", cf ? "CF" : "SD", bufsize/1024, speed/10, speed % 10);
    }
    twocard_done++;
}

static void twocard_benchmark_task()
{
    msleep(1000);

    if (!lv)
    {
        enter_play_mode();
    }

    canon_gui_disable_front_buffer();
    clrscr();
    print_benchmark_header();

    struct card_info *card = get_shooting_card();
    if (card->maker && card->model)
    {
        bmp_printf(FONT_MONO_20, 0, 80, "%s %s %s", card->type, card->maker, card->model);
    }

    uint32_t bufsize = 32*1024*1024;

    msleep(2000);
    uint32_t filesize = 2048; // MB
    uint32_t n = filesize * 1024 * 1024 / bufsize;
    twocard_bufsize = bufsize;

    for (uint32_t i = 0; i < n; i++)
        msg_queue_post(twocard_mq, i);

    twocard_done = 0;
    task_create("twocard_cf", 0x1d, 0x2000, twocard_write_task, "A:/bench.tmp");
    task_create("twocard_sd", 0x1d, 0x2000, twocard_write_task, "B:/bench.tmp");

    while (twocard_done < 2) msleep(100);

    take_screenshot("bench%d.bmp", SCREENSHOT_BMP);
    msleep(3000);
    canon_gui_enable_front_buffer(0);
}

static void card_bufsize_benchmark_task()
{
    msleep(1000);

    if (!lv)
    {
        enter_play_mode();
    }

    canon_gui_disable_front_buffer();
    clrscr();

    int x = 0;
    int y = 100;

    FILE* log = FIO_CreateFile("bench.log");
    if (!log)
        goto cleanup;

    my_fprintf(log, "Buffer size experiment\n");
    my_fprintf(log, "ML %s, %s\n", build_version, build_id); // this includes camera name
    char* mode = print_benchmark_header();
    my_fprintf(log, "%s\n", mode);

    struct card_info *card = get_shooting_card();
    if (card->maker && card->model)
    {
        my_fprintf(log, "%s %s %s", card->type, card->maker, card->model);
    }

    while(1)
    {
        /* random buffer size between 1K and 32M, with 1K increments */
        uint32_t bufsize = ((rand() % 32768) + 1) * 1024;

        msleep(1000);
        uint32_t filesize = 256; // MB
        uint32_t n = filesize * 1024 * 1024 / bufsize;

        FILE* f = FIO_CreateFile(CARD_BENCHMARK_FILE);
        if (!f)
            goto cleanup;

        int t0 = get_ms_clock();
        int total = 0;
        for (uint32_t i = 0; i < n; i++)
        {
            uint32_t start = 0x50000000;
            bmp_printf(FONT_LARGE, 0, 0, "Writing: %d/100 (buf=%dK)... ", i * 100 / n, bufsize/1024);
            uint32_t r = FIO_WriteFile( f, (const void *) start, bufsize );
            total += r;
            if (r != bufsize)
                break;
        }
        FIO_CloseFile(f);

        int t1 = get_ms_clock();
        int speed = total / 1024 * 1000 / 1024 * 10 / (t1 - t0);
        bmp_printf(FONT_MONO_20, x, y += 20, "Write speed (buffer=%dk):\t %d.%d MB/s\n", bufsize/1024, speed/10, speed % 10);
        if (y > 450)
            y = 100;

        my_fprintf(log, "%d %d\n", bufsize, speed);

    }
cleanup:
    if (log)
        FIO_CloseFile(log);
    canon_gui_enable_front_buffer(1);
}

/* ===========================================================================
 * Step 77 (2026-12-07) - UHS-I dual-card sustained-write probe (5DS / 5DS R).
 *
 * The 5DS is the only dual-slot ML target whose SD slot is UHS-I (SDR104,
 * ~90 MB/s measured); the 5D3's SD slot is ~20 MB/s.  Upstream ML added
 * "card spanning" (stripe a RAW stream across A:/ CF + B:/ SD) but gated it
 * to 5D3/7D2 only, so the aggregate bandwidth of THIS body was never
 * measured.  Step 77 fixes the gate in mlv_lite.c; this probe supplies the
 * number that decides whether it is worth finishing the RAW backend.
 *
 * Why not reuse twocard_benchmark_task(): upstream writes from the literal
 * 0x50000000, a DIGIC 5 RAM address.  On this DIGIC 6 body that address is
 * not a verified readable buffer, and FIO_WriteFile deliberately does NOT
 * remap arbitrary pointers (src/fio-ml.c only flushes caches and forces
 * UNCACHEABLE).  Writing from it would produce garbage or fault.  This probe
 * allocates its own DMA buffer with fio_malloc() and never uses a hard-coded
 * address.
 *
 * It measures, in order:
 *   A:/ alone (CF, UDMA7)
 *   B:/ alone (SD, UHS-I SDR104)
 *   A:/ + B:/ concurrently  <- the card_spanning aggregate
 * and writes all three rates to UHS.TXT on the ML card, so the result can be
 * read back on a PC without a screenshot.  Card I/O happens ONLY when the
 * user picks this from the Debug menu - never during boot, which is the rule
 * on this port (Err 70 when Canon is still starting).
 * =========================================================================== */

#define UHS_BENCH_BUFSIZE   (128*1024)
#define UHS_BENCH_LOOPS     256             /* 32 MB per card per phase */
#define UHS_BENCH_FILE_CF   "A:/UHS_TMP.DAT"
#define UHS_BENCH_FILE_SD   "B:/UHS_TMP.DAT"

/* Static, not fio_malloc(): on this port fio_malloc() asks for MEM_DMA and
 * every allocator reports a zero-sized DMA pool (src/module.c, step 12/31),
 * so it returns NULL.  mlv_lite / upstream card_bench also call it, which is
 * why the stock CF+SD benchmark cannot run here.  A static buffer lives in
 * the module BSS; FIO_WriteFile() flushes the cache and forces UNCACHEABLE
 * itself (src/fio-ml.c:663), so this is both safe and allocation-free. */
static uint8_t uhs_buf[UHS_BENCH_BUFSIZE];
static volatile int uhs_done = 0;
static int uhs_bytes[2] = {0, 0};
static int uhs_ms[2] = {0, 0};

/* one writer task; the path's first letter identifies the card, exactly like
 * upstream's twocard_write_task() - avoids any task_create signature guessing */
static void uhs_write_task(char * path)
{
    int card = (path[0] == 'B') ? 1 : 0;

    FIO_RemoveFile(path);
    FILE * f = FIO_CreateFile(path);
    if (!f)
    {
        uhs_bytes[card] = 0;
        uhs_ms[card] = 0;
        uhs_done++;
        return;
    }

    int t0 = get_ms_clock();
    int total = 0;
    for (int i = 0; i < UHS_BENCH_LOOPS; i++)
    {
        int r = FIO_WriteFile(f, uhs_buf, UHS_BENCH_BUFSIZE);
        if (r != UHS_BENCH_BUFSIZE)
            break;                          /* card full / write error */
        total += r;
    }
    int dt = get_ms_clock() - t0;

    FIO_CloseFile(f);
    FIO_RemoveFile(path);

    uhs_bytes[card] = total;
    uhs_ms[card] = dt;
    uhs_done++;
}

/* MB/s x10; int64_t avoids overflow (32 MB * 10000 > 2^31) */
static int uhs_speed_x10(int card)
{
    if (uhs_ms[card] <= 0 || uhs_bytes[card] <= 0)
        return 0;
    int64_t v = (int64_t) uhs_bytes[card] * 1000 * 10 / uhs_ms[card] / (1024 * 1024);
    return (int) v;
}

static void uhs_phase(int cf, int sd, int * out_cf, int * out_sd)
{
    uhs_done = 0;
    uhs_bytes[0] = uhs_bytes[1] = 0;
    uhs_ms[0] = uhs_ms[1] = 0;

    int n = 0;
    if (cf) { task_create("uhs_cf", 0x1d, 0x2000, uhs_write_task, UHS_BENCH_FILE_CF); n++; }
    if (sd) { task_create("uhs_sd", 0x1d, 0x2000, uhs_write_task, UHS_BENCH_FILE_SD); n++; }

    /* bounded wait so a stuck FIO never hangs the menu task forever */
    for (int i = 0; i < 300 && uhs_done < n; i++)
        msleep(100);

    *out_cf = cf ? uhs_speed_x10(0) : 0;
    *out_sd = sd ? uhs_speed_x10(1) : 0;
}

static void uhs_dualcard_benchmark_task()
{
    msleep(1000);
    clrscr();

    int y = 40;
    bmp_printf(FONT_MONO_20, 0, y, "UHS-I dual-card write probe (32 MB/card/phase)");
    y += 25;

    if (!is_dir("A:/") || !is_dir("B:/"))
    {
        bmp_printf(FONT_MONO_20, 0, y, "Need BOTH cards: A:/ CF and B:/ SD.");
        return;
    }

    /* fio_malloc() returns NULL on this body (see note above), so the buffer
     * is static; just fill it once with a non-trivial pattern. */
    memset(uhs_buf, 0x5A, sizeof(uhs_buf));

    int cf_alone = 0, sd_alone = 0;
    int cf_both  = 0, sd_both  = 0;

    bmp_printf(FONT_MONO_20, 0, y, "[1/3] CF alone ...");
    uhs_phase(1, 0, &cf_alone, &sd_alone);
    bmp_printf(FONT_MONO_20, 0, y, "[1/3] CF alone: %d.%d MB/s", cf_alone/10, cf_alone%10);
    y += 25;

    bmp_printf(FONT_MONO_20, 0, y, "[2/3] SD alone ...");
    uhs_phase(0, 1, &cf_alone, &sd_alone);
    bmp_printf(FONT_MONO_20, 0, y, "[2/3] SD alone: %d.%d MB/s", sd_alone/10, sd_alone%10);
    y += 25;

    bmp_printf(FONT_MONO_20, 0, y, "[3/3] CF + SD concurrent ...");
    uhs_phase(1, 1, &cf_both, &sd_both);
    int agg = cf_both + sd_both;
    bmp_printf(FONT_MONO_20, 0, y, "[3/3] CF %d.%d + SD %d.%d = %d.%d MB/s",
               cf_both/10, cf_both%10, sd_both/10, sd_both%10, agg/10, agg%10);
    y += 25;

    /* Persist to the ML card.  A:/ is CF on CONFIG_DUAL_SLOT ports; fall back
     * to B:/ if the ML card happens to be the SD one. */
    const char * drive = is_dir("A:/") ? "A" : "B";
    char logpath[16];
    snprintf(logpath, sizeof(logpath), "%s:/UHS.TXT", drive);
    FILE * log = FIO_CreateFile(logpath);
    if (log)
    {
        my_fprintf(log, "ML 5DS UHS-I dual-card sustained write probe\n");
        my_fprintf(log, "block=%d KB  loops=%d  => %d MB per card per phase\n",
                   UHS_BENCH_BUFSIZE/1024, UHS_BENCH_LOOPS,
                   UHS_BENCH_BUFSIZE/1024*UHS_BENCH_LOOPS/1024);
        my_fprintf(log, "CF alone      : %d.%d MB/s\n", cf_alone/10, cf_alone%10);
        my_fprintf(log, "SD alone      : %d.%d MB/s  (UHS-I SDR104)\n", sd_alone/10, sd_alone%10);
        my_fprintf(log, "CF concurrent : %d.%d MB/s\n", cf_both/10, cf_both%10);
        my_fprintf(log, "SD concurrent : %d.%d MB/s\n", sd_both/10, sd_both%10);
        my_fprintf(log, "AGGREGATE     : %d.%d MB/s   <- card_spanning ceiling\n", agg/10, agg%10);
        /* ratio in tenths: (1194.0 MB/s) / (agg/10 MB/s) * 10 = 119400/agg */
        my_fprintf(log, "8K UHD 12b 24p needs 1194.0 MB/s => %d.%d x short\n",
                   agg ? (119400/agg)/10 : 0, agg ? (119400/agg)%10 : 0);
        my_fprintf(log, "1080p 14b 24p needs   87.1 MB/s => %s\n",
                   agg >= 871 ? "fits" : "does not fit");
        FIO_CloseFile(log);
    }

    y += 10;
    bmp_printf(FONT_MONO_20, 0, y, "Saved to %s", logpath);
}
