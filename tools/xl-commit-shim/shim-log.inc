// SynthyBoy - XL commit shim: the lock-free ring the hooks write into, and the logger thread that drains it into the log file and the summary lines.
// Copyright (C) 2026 Safian Szabolcs
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Part of the single translation unit xl-commit-shim.c (included there, after the shared state); not compiled on its own.

static void ensure_layer_block_mapped(bool create);   // shim-display.inc: the logger thread maps the block when the takeover flag appears

// Ring buffer producer: reserve slot
static RingEntry *ring_reserve(uint64_t *out_seq) {
    uint64_t head = atomic_load_explicit(&g_ring_head, memory_order_relaxed);
    while (1) {
        uint64_t tail = atomic_load_explicit(&g_ring_tail, memory_order_acquire);
        if (head - tail >= RING_BUFFER_SIZE) {
            return NULL;
        }
        if (atomic_compare_exchange_weak_explicit(&g_ring_head, &head, head + 1,
                                                  memory_order_acq_rel, memory_order_relaxed)) {
            *out_seq = head + 1;
            return &g_ring[head & RING_BUFFER_MASK].entry;
        }
    }
}

static void ring_commit(uint64_t seq) {
    atomic_store_explicit(&g_ring[(seq - 1) & RING_BUFFER_MASK].seq, seq, memory_order_release);
}

static void ring_enqueue_commit(uint64_t time_ns, pid_t tid, uint32_t flags, uint32_t item_count,
                               bool has_user_data, int ret, int err, int call_site,
                               uint64_t duration_ns, bool is_merged, bool is_fallback,
                               bool is_nonblock_skipped,
                               bool include_items, const ShimPropItem *items, uint32_t num_items) {
    uint64_t seq = 0;
    RingEntry *e = ring_reserve(&seq);
    if (!e) return;

    e->type = ENTRY_COMMIT;
    e->time_ns = time_ns;
    e->tid = tid;
    e->flags = flags;
    e->item_count = item_count;
    e->has_user_data = has_user_data;
    e->ret = ret;
    e->err = err;
    e->call_site = call_site;
    e->duration_ns = duration_ns;
    e->is_merged = is_merged;
    e->is_fallback = is_fallback;
    e->is_nonblock_skipped = is_nonblock_skipped;
    e->has_items = include_items;
    e->num_items = 0;
    e->msg[0] = '\0';

    if (include_items && items && num_items > 0) {
        uint32_t n = num_items;
        if (n > RING_ENTRY_MAX_ITEMS) n = RING_ENTRY_MAX_ITEMS;
        e->num_items = n;
        memcpy(e->items, items, n * sizeof(ShimPropItem));
    }

    ring_commit(seq);
}

static void ring_enqueue_stage2(uint64_t time_ns, pid_t tid, int ret, int err, uint64_t duration_ns) {
    uint64_t seq = 0;
    RingEntry *e = ring_reserve(&seq);
    if (!e) return;

    e->type = ENTRY_STAGE2;
    e->time_ns = time_ns;
    e->tid = tid;
    e->flags = DRM_MODE_ATOMIC_TEST_ONLY;
    e->item_count = 0;
    e->has_user_data = false;
    e->ret = ret;
    e->err = err;
    e->call_site = CALL_SITE_FRAME;
    e->duration_ns = duration_ns;
    e->is_merged = false;
    e->is_fallback = false;
    e->is_nonblock_skipped = false;
    e->has_items = false;
    e->num_items = 0;
    e->msg[0] = '\0';

    ring_commit(seq);
}

static void ring_enqueue_msg(const char *msg) {
    uint64_t seq = 0;
    RingEntry *e = ring_reserve(&seq);
    if (!e) return;

    e->type = ENTRY_MSG;
    e->time_ns = shim_monotonic_ns();
    e->tid = shim_gettid();
    e->flags = 0;
    e->item_count = 0;
    e->has_user_data = false;
    e->ret = 0;
    e->err = 0;
    e->call_site = CALL_SITE_OTHER;
    e->duration_ns = 0;
    e->is_merged = false;
    e->is_fallback = false;
    e->is_nonblock_skipped = false;
    e->has_items = false;
    e->num_items = 0;
    strncpy(e->msg, msg, sizeof(e->msg) - 1);
    e->msg[sizeof(e->msg) - 1] = '\0';

    ring_commit(seq);
}

static void ensure_logger_started(void) {
    if (!atomic_load_explicit(&g_logger_started, memory_order_relaxed)) {
        atomic_store_explicit(&g_logger_started, true, memory_order_release);
        pthread_mutex_lock(&g_start_mutex);
        pthread_cond_signal(&g_start_cond);
        pthread_mutex_unlock(&g_start_mutex);
    }
}

// Logger file output & summary formatting
static size_t g_log_bytes_written = 0;
static bool g_log_capped = false;

static void write_log_line(FILE *fp, const char *line) {
    if (!fp || g_log_capped) return;
    size_t len = strlen(line);
    if (g_log_bytes_written + len > MAX_LOG_SIZE) {
        static const char cap_msg[] = "[xl-commit-shim] Log file reached 4 MB limit, stopping logging.\n";
        fwrite(cap_msg, 1, sizeof(cap_msg) - 1, fp);
        fflush(fp);
        g_log_bytes_written += sizeof(cap_msg) - 1;
        g_log_capped = true;
        return;
    }
    fwrite(line, 1, len, fp);
    g_log_bytes_written += len;
}

static int compare_u64(const void *a, const void *b) {
    uint64_t val_a = *(const uint64_t *)a;
    uint64_t val_b = *(const uint64_t *)b;
    if (val_a < val_b) return -1;
    if (val_a > val_b) return 1;
    return 0;
}

static void update_summary_with_commit(const RingEntry *e) {
    if (e->is_fallback) {
        g_summary.fallbacks++;
    }
    if (e->is_nonblock_skipped) {
        g_summary.nonblock_skipped++;
    }
    if (e->is_merged) {
        g_summary.merged_commits++;
        if (g_summary.merged_duration_count < MAX_SUMMARY_DURATIONS) {
            g_summary.merged_durations[g_summary.merged_duration_count++] = e->duration_ns;
        }
    } else {
        if (e->call_site < CALL_SITE_COUNT) {
            g_summary.site_commits[e->call_site]++;
        }
        if (g_summary.duration_count < MAX_SUMMARY_DURATIONS) {
            g_summary.durations[g_summary.duration_count++] = e->duration_ns;
        }
    }
    if (e->ret == 0) {
        g_summary.ret_ok++;
    } else {
        g_summary.ret_err++;
    }

    bool found_tid = false;
    for (uint32_t i = 0; i < g_summary.num_tids; i++) {
        if (g_summary.tids[i].tid == e->tid) {
            g_summary.tids[i].count++;
            found_tid = true;
            break;
        }
    }
    if (!found_tid && g_summary.num_tids < MAX_SUMMARY_TIDS) {
        g_summary.tids[g_summary.num_tids].tid = e->tid;
        g_summary.tids[g_summary.num_tids].count = 1;
        g_summary.num_tids++;
    }
}

static void write_summary_line(FILE *fp, uint64_t elapsed_ns) {
    if (!fp || g_log_capped) return;

    double sec = (elapsed_ns > 0) ? ((double)elapsed_ns / 1e9) : 5.0;
    if (sec <= 0.0) sec = 1.0;

    double rate_frame = (double)g_summary.site_commits[CALL_SITE_FRAME] / sec;
    double rate_cursor = (double)g_summary.site_commits[CALL_SITE_CURSOR] / sec;
    double rate_other = (double)g_summary.site_commits[CALL_SITE_OTHER] / sec;
    double rate_merged = (double)g_summary.merged_commits / sec;

    uint64_t min_dur = 0, med_dur = 0, p99_dur = 0, max_dur = 0;
    if (g_summary.duration_count > 0) {
        qsort(g_summary.durations, g_summary.duration_count, sizeof(uint64_t), compare_u64);
        min_dur = g_summary.durations[0];
        med_dur = g_summary.durations[g_summary.duration_count / 2];
        p99_dur = g_summary.durations[(g_summary.duration_count * 99) / 100];
        max_dur = g_summary.durations[g_summary.duration_count - 1];
    }

    uint64_t m_min_dur = 0, m_med_dur = 0, m_p99_dur = 0, m_max_dur = 0;
    if (g_summary.merged_duration_count > 0) {
        qsort(g_summary.merged_durations, g_summary.merged_duration_count, sizeof(uint64_t), compare_u64);
        m_min_dur = g_summary.merged_durations[0];
        m_med_dur = g_summary.merged_durations[g_summary.merged_duration_count / 2];
        m_p99_dur = g_summary.merged_durations[(g_summary.merged_duration_count * 99) / 100];
        m_max_dur = g_summary.merged_durations[g_summary.merged_duration_count - 1];
    }

    char tid_buf[256];
    int tid_pos = 0;
    tid_buf[0] = '\0';
    for (uint32_t i = 0; i < g_summary.num_tids; i++) {
        if (i > 0 && tid_pos < (int)sizeof(tid_buf) - 2) {
            tid_pos += snprintf(tid_buf + tid_pos, sizeof(tid_buf) - tid_pos, ", "); SB_CLAMP_POS(tid_pos, tid_buf);
        }
        if (tid_pos < (int)sizeof(tid_buf) - 24) {
            tid_pos += snprintf(tid_buf + tid_pos, sizeof(tid_buf) - tid_pos, "%d:%u",
                                (int)g_summary.tids[i].tid, g_summary.tids[i].count); SB_CLAMP_POS(tid_pos, tid_buf);
        }
    }

    char summary_line[1024];
    snprintf(summary_line, sizeof(summary_line),
             "[SUMMARY 5s] rate(frame)=%.1f/s rate(cursor)=%.1f/s rate(other)=%.1f/s rate(merged)=%.1f/s | tids={%s} | "
             "dur_ns min=%llu med=%llu p99=%llu max=%llu | "
             "merged_dur_ns min=%llu med=%llu p99=%llu max=%llu | "
             "fallbacks=%u nonblock_skipped=%u | "
             "guard_checked=%u guard_match=%u guard_mismatch=%u guard_unknown=%u guard_map_errors=%u plane_off_added=%u | "
             "ret={0:%u, err:%u}\n",
             rate_frame, rate_cursor, rate_other, rate_merged, tid_buf,
             (unsigned long long)min_dur, (unsigned long long)med_dur,
             (unsigned long long)p99_dur, (unsigned long long)max_dur,
             (unsigned long long)m_min_dur, (unsigned long long)m_med_dur,
             (unsigned long long)m_p99_dur, (unsigned long long)m_max_dur,
             g_summary.fallbacks, g_summary.nonblock_skipped,
             atomic_load_explicit(&g_guard_checked, memory_order_relaxed),
             atomic_load_explicit(&g_guard_match, memory_order_relaxed),
             atomic_load_explicit(&g_guard_mismatch, memory_order_relaxed),
             atomic_load_explicit(&g_guard_unknown, memory_order_relaxed),
             atomic_load_explicit(&g_guard_map_errors, memory_order_relaxed),
             atomic_load_explicit(&g_plane_off_added, memory_order_relaxed),
             g_summary.ret_ok, g_summary.ret_err);

    write_log_line(fp, summary_line);
    memset(&g_summary, 0, sizeof(g_summary));
}

static void drain_ring_buffer(FILE *fp) {
    uint64_t tail = atomic_load_explicit(&g_ring_tail, memory_order_relaxed);
    while (1) {
        uint64_t expected_seq = tail + 1;
        uint32_t slot = tail & RING_BUFFER_MASK;
        if (atomic_load_explicit(&g_ring[slot].seq, memory_order_acquire) != expected_seq) {
            break;
        }

        const RingEntry *e = &g_ring[slot].entry;
        char line[2048];

        if (e->type == ENTRY_COMMIT) {
            update_summary_with_commit(e);
            const char *site_name = "other";
            if (e->call_site == CALL_SITE_FRAME) site_name = "frame";
            else if (e->call_site == CALL_SITE_CURSOR) site_name = "cursor";

            int pos = snprintf(line, sizeof(line),
                               "commit time_ns=%llu tid=%d site=%s%s flags=0x%x items=%u userdata=%d ret=%d dur_ns=%llu",
                               (unsigned long long)e->time_ns, (int)e->tid, site_name,
                               e->is_merged ? " (merged)" : (e->is_nonblock_skipped ? " (nonblock_skipped)" : ""),
                               e->flags, e->item_count, e->has_user_data ? 1 : 0,
                               e->ret, (unsigned long long)e->duration_ns);

            if (e->has_items && e->num_items > 0) {
                pos += snprintf(line + pos, sizeof(line) - pos, " items=["); SB_CLAMP_POS(pos, line);
                for (uint32_t i = 0; i < e->num_items; i++) {
                    pos += snprintf(line + pos, sizeof(line) - pos, "%s%u:%u=%llu",
                                    (i > 0) ? ", " : "",
                                    e->items[i].object_id,
                                    e->items[i].property_id,
                                    (unsigned long long)e->items[i].value); SB_CLAMP_POS(pos, line);
                    if (pos >= (int)sizeof(line) - 32) break;
                }
                pos += snprintf(line + pos, sizeof(line) - pos, "]"); SB_CLAMP_POS(pos, line);
            }
            snprintf(line + pos, sizeof(line) - pos, "\n");
            write_log_line(fp, line);
        } else if (e->type == ENTRY_STAGE2) {
            snprintf(line, sizeof(line),
                     "[STAGE2] TEST_ONLY commit time_ns=%llu tid=%d ret=%d errno=%d dur_ns=%llu\n",
                     (unsigned long long)e->time_ns, (int)e->tid, e->ret, e->err,
                     (unsigned long long)e->duration_ns);
            write_log_line(fp, line);
        } else if (e->type == ENTRY_MSG) {
            snprintf(line, sizeof(line), "%s\n", e->msg);
            write_log_line(fp, line);
        }

        tail++;
    }
    atomic_store_explicit(&g_ring_tail, tail, memory_order_release);
}

static void poll_takeover_flag(void) {
    bool tk = (access(takeover_flag_path(), F_OK) == 0);
    bool was_on = atomic_load_explicit(&g_takeover_enabled, memory_order_acquire);
    if (!tk) {
        if (g_layer_block) {
            layer_block_set_active(g_layer_block, 0u);
        }
        atomic_store_explicit(&g_takeover_enabled, false, memory_order_release);
        atomic_store_explicit(&g_takeover_failed, false, memory_order_relaxed);
        atomic_store_explicit(&g_takeover_consec_failures, 0, memory_order_relaxed);
        if (was_on) {
            ring_enqueue_msg("[TAKEOVER] Disabled (hook_active=0)");
        }
    } else if (!atomic_load_explicit(&g_takeover_failed, memory_order_acquire)) {
        if (g_layer_block == NULL) {
            ensure_layer_block_mapped(true);
        }
        if (g_layer_block) {
            layer_block_set_active(g_layer_block, 1u);
        }
        atomic_store_explicit(&g_takeover_enabled, true, memory_order_release);
        if (!was_on) {
            ring_enqueue_msg("[TAKEOVER] Enabled");
        }
    }
}

// Background logger thread
static void *logger_thread_func(void *arg) {
    (void)arg;
    struct sched_param param;
    param.sched_priority = 0;
    pthread_setschedparam(pthread_self(), SCHED_OTHER, &param);
#ifdef __linux__
    nice(10);
#endif

    pthread_mutex_lock(&g_start_mutex);
    while (!atomic_load_explicit(&g_logger_started, memory_order_acquire)) {
        pthread_cond_wait(&g_start_cond, &g_start_mutex);
    }
    pthread_mutex_unlock(&g_start_mutex);

    FILE *fp = NULL;
    uint64_t last_summary_ns = shim_monotonic_ns();
    int tick = 0;

    while (!atomic_load_explicit(&g_logger_stop, memory_order_relaxed)) {
        struct timespec ts = { 0, 100000000L }; // 100 ms
        nanosleep(&ts, NULL);
        if (atomic_load_explicit(&g_logger_stop, memory_order_relaxed)) {
            break;
        }

        // Poll takeover flag every 100 ms for rapid on/off response
        poll_takeover_flag();

        if (++tick < 10) {
            continue;
        }
        tick = 0;

        bool s2 = (access(DEFAULT_STAGE2_FLAG_PATH, F_OK) == 0);
        atomic_store_explicit(&g_stage2_enabled, s2, memory_order_release);

        bool s3 = (access(DEFAULT_STAGE3_FLAG_PATH, F_OK) == 0);
        if (!s3) {
            atomic_store_explicit(&g_stage3_failed, false, memory_order_relaxed);
            atomic_store_explicit(&g_stage3_enabled, false, memory_order_release);
        } else {
            if (!atomic_load_explicit(&g_stage3_failed, memory_order_relaxed)) {
                atomic_store_explicit(&g_stage3_enabled, true, memory_order_release);
            }
        }

        if (!fp && !g_log_capped) {
            fp = fopen("/tmp/xl-commit-shim.log", "a");
            if (fp) {
                struct stat st;
                if (fstat(fileno(fp), &st) == 0) {
                    g_log_bytes_written = (size_t)st.st_size;
                }
            }
        }

        drain_ring_buffer(fp);

        uint64_t now_ns = shim_monotonic_ns();
        if (now_ns - last_summary_ns >= 5000000000ULL) {
            write_summary_line(fp, now_ns - last_summary_ns);
            last_summary_ns = now_ns;
        }

        if (fp) {
            fflush(fp);
        }
    }

    if (fp) {
        drain_ring_buffer(fp);
        fclose(fp);
    }
    return NULL;
}
