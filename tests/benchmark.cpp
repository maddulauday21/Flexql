#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <string>
#include <vector>
#include <random>
#include "common/flexql.h"

/* ------------------------------------------------------------------ */
/*  Helpers                                                           */
/* ------------------------------------------------------------------ */

static double now_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(
        steady_clock::now().time_since_epoch()).count();
}

static int null_callback(void*, int, char**, char**) { return 0; }

static int count_callback(void *data, int, char**, char**) {
    (*(int64_t*)data)++;
    return 0;
}

static void exec_or_die(FlexQL *db, const char *sql,
                         int (*cb)(void*,int,char**,char**) = nullptr,
                         void *arg = nullptr) {
    char *err = nullptr;
    int rc = flexql_exec(db, sql, cb, arg, &err);
    if (rc != FLEXQL_OK) {
        fprintf(stderr, "FATAL: %s\n  SQL: %s\n", err ? err : "unknown", sql);
        if (err) flexql_free(err);
        exit(1);
    }
}

/* ------------------------------------------------------------------ */
/*  Random data generators                                            */
/* ------------------------------------------------------------------ */

static const char *FIRST_NAMES[] = {
    "Alice","Bob","Charlie","Diana","Eve","Frank","Grace","Hank",
    "Ivy","Jack","Karen","Leo","Mona","Nick","Olivia","Paul",
    "Quinn","Rose","Sam","Tina","Uma","Vince","Wendy","Xander","Yara","Zane"
};
static const int NUM_FIRST = sizeof(FIRST_NAMES) / sizeof(FIRST_NAMES[0]);

static const char *LAST_NAMES[] = {
    "Smith","Johnson","Williams","Brown","Jones","Garcia","Miller","Davis",
    "Rodriguez","Martinez","Anderson","Taylor","Thomas","Moore","Jackson","Lee",
    "Harris","Clark","Lewis","Walker","Hall","Allen","Young","King"
};
static const int NUM_LAST = sizeof(LAST_NAMES) / sizeof(LAST_NAMES[0]);

static const char *DOMAINS[] = {
    "gmail.com","yahoo.com","outlook.com","university.edu","company.org"
};
static const int NUM_DOMAINS = sizeof(DOMAINS) / sizeof(DOMAINS[0]);

/* ------------------------------------------------------------------ */
/*  Main benchmark                                                    */
/* ------------------------------------------------------------------ */

int main(int argc, char *argv[]) {
    const char *host = "127.0.0.1";
    int port = 9000;
    int num_rows = 100000;
    int num_point_queries = 1000;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--host") == 0)
            host = argv[++i];
        else if (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--port") == 0)
            port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--rows") == 0)
            num_rows = atoi(argv[++i]);
        else if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--queries") == 0)
            num_point_queries = atoi(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0) {
            printf("Usage: flexql-benchmark [options]\n"
                   "  -h, --host HOST     Server host (default 127.0.0.1)\n"
                   "  -p, --port PORT     Server port (default 9000)\n"
                   "  -n, --rows N        Number of rows to insert (default 100000)\n"
                   "  -q, --queries N     Number of point queries (default 1000)\n");
            return 0;
        }
    }

    printf("============================================================\n");
    printf("  FlexQL Benchmark\n");
    printf("============================================================\n");
    printf("  Server:          %s:%d\n", host, port);
    printf("  Rows to insert:  %d\n", num_rows);
    printf("  Point queries:   %d\n", num_point_queries);
    printf("============================================================\n\n");

    /* ---- Connect ---- */
    FlexQL *db;
    int rc = flexql_open(host, port, &db);
    if (rc != FLEXQL_OK) {
        fprintf(stderr, "Cannot connect to FlexQL server at %s:%d\n", host, port);
        return 1;
    }
    printf("[OK] Connected to server\n\n");

    /* ================================================================ */
    /*  Phase 1: CREATE TABLE                                           */
    /* ================================================================ */
    printf("--- Phase 1: CREATE TABLE ---\n");
    double t0 = now_us();
    exec_or_die(db,
        "CREATE TABLE benchmark("
        "ID INT PRIMARY KEY NOT NULL,"
        "FIRST_NAME TEXT NOT NULL,"
        "LAST_NAME TEXT NOT NULL,"
        "EMAIL TEXT NOT NULL,"
        "SCORE DECIMAL NOT NULL);");
    double t1 = now_us();
    double create_time_us = t1 - t0;
    printf("[OK] Table created\n");
    printf("     Time for single CREATE TABLE:  %.0f us  (%.3f ms)\n\n",
           create_time_us, create_time_us / 1000.0);

    /* ================================================================ */
    /*  Phase 2: INSERT                                                 */
    /* ================================================================ */
    printf("--- Phase 2: INSERT %d rows ---\n", num_rows);
    std::mt19937 rng(42);

    double total_insert_us = 0;
    double min_insert_us = 1e18, max_insert_us = 0;
    int report_interval = num_rows / 10;
    if (report_interval < 1) report_interval = 1;
    double phase_start = now_us();

    for (int i = 1; i <= num_rows; i++) {
        const char *first = FIRST_NAMES[rng() % NUM_FIRST];
        const char *last  = LAST_NAMES[rng() % NUM_LAST];
        const char *dom   = DOMAINS[rng() % NUM_DOMAINS];
        double score = (rng() % 10000) / 100.0;

        char sql[512];
        snprintf(sql, sizeof(sql),
            "INSERT INTO benchmark VALUES(%d,'%s','%s','%s.%s@%s',%.2f);",
            i, first, last, first, last, dom, score);

        t0 = now_us();
        exec_or_die(db, sql);
        t1 = now_us();

        double dt = t1 - t0;
        total_insert_us += dt;
        if (dt < min_insert_us) min_insert_us = dt;
        if (dt > max_insert_us) max_insert_us = dt;

        if (i % report_interval == 0) {
            double elapsed_sec = (now_us() - phase_start) / 1e6;
            double rate = i / elapsed_sec;
            printf("  [%3d%%] %d / %d rows  (%.0f rows/sec, %.1fs elapsed)\n",
                   (i * 100) / num_rows, i, num_rows, rate, elapsed_sec);
        }
    }

    double insert_wall_sec = (now_us() - phase_start) / 1e6;
    double avg_insert_us = total_insert_us / num_rows;
    double insert_rate = num_rows / insert_wall_sec;

    printf("[OK] Inserted %d rows in %.2f sec\n", num_rows, insert_wall_sec);
    printf("     Throughput:            %.0f rows/sec\n", insert_rate);
    printf("     Single INSERT time:    avg %.0f us  |  min %.0f us  |  max %.0f us\n",
           avg_insert_us, min_insert_us, max_insert_us);
    printf("                            avg %.3f ms  |  min %.3f ms  |  max %.3f ms\n\n",
           avg_insert_us / 1000, min_insert_us / 1000, max_insert_us / 1000);

    /* ================================================================ */
    /*  Phase 3: SELECT * (full scan)                                   */
    /* ================================================================ */
    printf("--- Phase 3: SELECT * (full table scan) ---\n");
    int64_t row_count = 0;
    t0 = now_us();
    exec_or_die(db, "SELECT * FROM benchmark;", count_callback, &row_count);
    t1 = now_us();
    double scan_time_us = t1 - t0;
    double scan_time_sec = scan_time_us / 1e6;
    printf("[OK] Full scan returned %lld rows\n", (long long)row_count);
    printf("     Time for single SELECT *:  %.0f us  (%.3f ms / %.2f sec)\n",
           scan_time_us, scan_time_us / 1000, scan_time_sec);
    printf("     Throughput:                %.0f rows/sec\n\n",
           row_count / scan_time_sec);

    /* ================================================================ */
    /*  Phase 4: Indexed point queries (WHERE on PK)                    */
    /* ================================================================ */
    printf("--- Phase 4: %d indexed point queries (SELECT WHERE ID = ?) ---\n",
           num_point_queries);
    std::uniform_int_distribution<int> dist(1, num_rows);
    int64_t hits = 0;
    double total_point_us = 0;
    double min_point_us = 1e18, max_point_us = 0;

    for (int i = 0; i < num_point_queries; i++) {
        int target = dist(rng);
        char sql[128];
        snprintf(sql, sizeof(sql),
            "SELECT * FROM benchmark WHERE ID = %d;", target);
        int64_t cnt = 0;
        t0 = now_us();
        exec_or_die(db, sql, count_callback, &cnt);
        t1 = now_us();
        double dt = t1 - t0;
        total_point_us += dt;
        if (dt < min_point_us) min_point_us = dt;
        if (dt > max_point_us) max_point_us = dt;
        hits += cnt;
    }

    double avg_point_us = total_point_us / num_point_queries;
    double point_wall_sec = total_point_us / 1e6;

    printf("[OK] %d point queries in %.2f sec\n", num_point_queries, point_wall_sec);
    printf("     Rows returned:              %lld (expected %d)\n",
           (long long)hits, num_point_queries);
    printf("     Single query time:          avg %.0f us  |  min %.0f us  |  max %.0f us\n",
           avg_point_us, min_point_us, max_point_us);
    printf("     Throughput:                 %.0f queries/sec\n\n",
           num_point_queries / point_wall_sec);

    /* ================================================================ */
    /*  Phase 5: Non-indexed filter scans (WHERE on TEXT column)        */
    /* ================================================================ */
    int num_filter_queries = 100;
    printf("--- Phase 5: %d non-indexed filter scans (SELECT WHERE FIRST_NAME = ?) ---\n",
           num_filter_queries);
    int64_t filter_hits = 0;
    double total_filter_us = 0;
    double min_filter_us = 1e18, max_filter_us = 0;

    for (int i = 0; i < num_filter_queries; i++) {
        const char *name = FIRST_NAMES[rng() % NUM_FIRST];
        char sql[256];
        snprintf(sql, sizeof(sql),
            "SELECT * FROM benchmark WHERE FIRST_NAME = '%s';", name);
        t0 = now_us();
        exec_or_die(db, sql, count_callback, &filter_hits);
        t1 = now_us();
        double dt = t1 - t0;
        total_filter_us += dt;
        if (dt < min_filter_us) min_filter_us = dt;
        if (dt > max_filter_us) max_filter_us = dt;
    }

    double avg_filter_us = total_filter_us / num_filter_queries;
    double filter_wall_sec = total_filter_us / 1e6;

    printf("[OK] %d filtered scans in %.2f sec\n", num_filter_queries, filter_wall_sec);
    printf("     Total rows matched:         %lld\n", (long long)filter_hits);
    printf("     Single scan time:           avg %.0f us  |  min %.0f us  |  max %.0f us\n",
           avg_filter_us, min_filter_us, max_filter_us);
    printf("                                 avg %.3f ms  |  min %.3f ms  |  max %.3f ms\n\n",
           avg_filter_us / 1000, min_filter_us / 1000, max_filter_us / 1000);

    /* ================================================================ */
    /*  Phase 6: SELECT specific columns (projection)                   */
    /* ================================================================ */
    printf("--- Phase 6: SELECT specific columns (projection scan) ---\n");
    row_count = 0;
    t0 = now_us();
    exec_or_die(db, "SELECT FIRST_NAME, EMAIL FROM benchmark;",
                count_callback, &row_count);
    t1 = now_us();
    double proj_time_us = t1 - t0;
    printf("[OK] Projection scan returned %lld rows\n", (long long)row_count);
    printf("     Time for single execution:  %.0f us  (%.3f ms / %.2f sec)\n\n",
           proj_time_us, proj_time_us / 1000, proj_time_us / 1e6);

    /* ================================================================ */
    /*  Phase 7: Cache hit test (repeated identical query)              */
    /* ================================================================ */
    printf("--- Phase 7: Cache hit test (same query x1000) ---\n");
    int num_cache_queries = 1000;
    double total_cache_us = 0;
    double min_cache_us = 1e18, max_cache_us = 0;

    /* Prime the cache with one execution */
    exec_or_die(db, "SELECT * FROM benchmark WHERE ID = 1;",
                null_callback, nullptr);

    for (int i = 0; i < num_cache_queries; i++) {
        t0 = now_us();
        exec_or_die(db, "SELECT * FROM benchmark WHERE ID = 1;",
                    null_callback, nullptr);
        t1 = now_us();
        double dt = t1 - t0;
        total_cache_us += dt;
        if (dt < min_cache_us) min_cache_us = dt;
        if (dt > max_cache_us) max_cache_us = dt;
    }

    double avg_cache_us = total_cache_us / num_cache_queries;
    double cache_wall_sec = total_cache_us / 1e6;

    printf("[OK] %d cached queries in %.2f sec\n", num_cache_queries, cache_wall_sec);
    printf("     Single cached query time:   avg %.0f us  |  min %.0f us  |  max %.0f us\n\n",
           avg_cache_us, min_cache_us, max_cache_us);

    /* ================================================================ */
    /*  Summary                                                         */
    /* ================================================================ */
    printf("============================================================\n");
    printf("  BENCHMARK SUMMARY  (%d rows)\n", num_rows);
    printf("============================================================\n");
    printf("\n");
    printf("  %-36s %12s %12s %12s %12s\n",
           "Operation", "Total", "Avg/exec", "Min/exec", "Max/exec");
    printf("  %-36s %12s %12s %12s %12s\n",
           "------------------------------------",
           "------------", "------------", "------------", "------------");
    printf("  %-36s %10.2f s %9.0f us %9.0f us %9.0f us\n",
           "CREATE TABLE (1 exec)",
           create_time_us / 1e6, create_time_us, create_time_us, create_time_us);
    printf("  %-36s %10.2f s %9.0f us %9.0f us %9.0f us\n",
           "INSERT (per row)",
           insert_wall_sec, avg_insert_us, min_insert_us, max_insert_us);
    printf("  %-36s %10.2f s %9.0f us %9s %9s\n",
           "SELECT * full scan (1 exec)",
           scan_time_sec, scan_time_us, "-", "-");
    printf("  %-36s %10.2f s %9.0f us %9.0f us %9.0f us\n",
           "SELECT WHERE pk=? (indexed)",
           point_wall_sec, avg_point_us, min_point_us, max_point_us);
    printf("  %-36s %10.2f s %9.0f us %9.0f us %9.0f us\n",
           "SELECT WHERE col=? (full scan)",
           filter_wall_sec, avg_filter_us, min_filter_us, max_filter_us);
    printf("  %-36s %10.2f s %9.0f us %9s %9s\n",
           "SELECT cols (projection, 1 exec)",
           proj_time_us / 1e6, proj_time_us, "-", "-");
    printf("  %-36s %10.2f s %9.0f us %9.0f us %9.0f us\n",
           "Cached query (cache hit)",
           cache_wall_sec, avg_cache_us, min_cache_us, max_cache_us);
    printf("\n");
    printf("  INSERT throughput:  %.0f rows/sec\n", insert_rate);
    printf("  Scan throughput:    %.0f rows/sec\n", row_count / scan_time_sec);
    printf("============================================================\n");

    flexql_close(db);
    return 0;
}
