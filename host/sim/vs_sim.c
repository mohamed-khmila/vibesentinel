/**
 * @file vs_sim.c
 * @brief Host simulator: a virtual machine degrades while the real firmware
 *        analytics pipeline watches it.
 *
 * Timeline of a fault scenario (one window = one measurement):
 *   0 .. 29    commissioning on a healthy machine
 *   30 .. 69   healthy operation
 *   70 ..      the fault appears and its severity ramps linearly to 1.0
 *              over --ramp windows (default 120)
 *
 * Example:
 *   ./vs_sim --scenario bearing           # human-readable timeline
 *   ./vs_sim --scenario looseness --csv looseness.csv
 *   ./vs_sim --scenario healthy --windows 600 --expect-normal   # CI check
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vs/pipeline.h"
#include "vs/siggen.h"

#define FAULT_ONSET 70

typedef struct {
    vs_fault_t fault;
    int windows;
    int ramp;
    uint32_t seed;
    bool quiet;
    bool expect_alarm;
    bool expect_normal;
    const char *csv;
} options_t;

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--scenario healthy|imbalance|bearing|looseness] [--windows N]\n"
            "          [--ramp N] [--seed N] [--csv FILE] [--quiet]\n"
            "          [--expect-alarm] [--expect-normal]\n",
            argv0);
}

static int parse(int argc, char **argv, options_t *o)
{
    *o = (options_t){.fault = VS_FAULT_BEARING_OUTER, .windows = 0, .ramp = 120, .seed = 42u};
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const bool has_val = (i + 1 < argc);
        if (strcmp(a, "--scenario") == 0 && has_val) {
            const char *s = argv[++i];
            if (strcmp(s, "healthy") == 0) o->fault = VS_FAULT_NONE;
            else if (strcmp(s, "imbalance") == 0) o->fault = VS_FAULT_IMBALANCE;
            else if (strcmp(s, "bearing") == 0) o->fault = VS_FAULT_BEARING_OUTER;
            else if (strcmp(s, "looseness") == 0) o->fault = VS_FAULT_LOOSENESS;
            else return -1;
        } else if (strcmp(a, "--windows") == 0 && has_val) {
            o->windows = atoi(argv[++i]);
        } else if (strcmp(a, "--ramp") == 0 && has_val) {
            o->ramp = atoi(argv[++i]);
        } else if (strcmp(a, "--seed") == 0 && has_val) {
            o->seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(a, "--csv") == 0 && has_val) {
            o->csv = argv[++i];
        } else if (strcmp(a, "--quiet") == 0) {
            o->quiet = true;
        } else if (strcmp(a, "--expect-alarm") == 0) {
            o->expect_alarm = true;
        } else if (strcmp(a, "--expect-normal") == 0) {
            o->expect_normal = true;
        } else {
            return -1;
        }
    }
    if (o->windows <= 0) {
        o->windows = FAULT_ONSET + o->ramp + 20;
    }
    if (o->ramp <= 0) {
        o->ramp = 1;
    }
    return 0;
}

static void bar(float index)
{
    /* 1 char = 0.1 of the warning level, capped at 40 chars (index 4.0). */
    int n = (int)(index * 10.0f + 0.5f);
    if (n > 40) n = 40;
    for (int i = 0; i < 40; ++i) {
        putchar(i < n ? (i < 10 ? '=' : (i < 30 ? '#' : '!')) : (i == 10 || i == 30 ? '|' : ' '));
    }
}

int main(int argc, char **argv)
{
    options_t o;
    if (parse(argc, argv, &o) != 0) {
        usage(argv[0]);
        return 2;
    }

    static vs_pipeline_t p;
    vs_pipeline_init(&p, NULL, NULL);
    vs_siggen_t g;
    vs_siggen_init(&g, o.seed);

    /* A specific machine: a 1740 rpm fan with average balance quality. */
    vs_machine_t m = {.shaft_hz = 29.0f, .a1 = 0.035f, .a2 = 0.007f, .noise_sd = 0.015f};

    FILE *csv = NULL;
    if (o.csv) {
        csv = fopen(o.csv, "w");
        if (!csv) {
            perror(o.csv);
            return 2;
        }
        fprintf(csv, "window,severity,state,score,health_index,threshold,published");
        for (int i = 0; i < VS_NUM_FEATURES; ++i) fprintf(csv, ",%s", vs_feature_name((vs_feature_index_t)i));
        fputc('\n', csv);
    }

    if (!o.quiet) {
        printf("VibeSentinel host simulation | model %s | fault: %s | seed %u\n",
               p.model->version, vs_fault_name(o.fault), (unsigned)o.seed);
        printf("health index bar: '|' at 1.0 = WARNING level, '|' at 3.0 = ALARM level\n\n");
        printf(" win  sev   state          score  index   0         1.0                 3.0\n");
    }

    static float x[VS_WINDOW_LEN];
    int first_warning = -1, first_alarm = -1, false_alerts = 0, published = 0;
    float sev_at_warning = 0.0f;
    int64_t t_ms = 0;
    vs_health_state_t final_state = VS_STATE_COMMISSIONING;

    for (int w = 0; w < o.windows; ++w) {
        float sev = 0.0f;
        if (o.fault != VS_FAULT_NONE && w >= FAULT_ONSET) {
            sev = (float)(w - FAULT_ONSET + 1) / (float)o.ramp;
            if (sev > 1.0f) sev = 1.0f;
            m.fault = o.fault;
        }
        m.severity = sev;
        vs_siggen_fill(&g, &m, x, VS_WINDOW_LEN, VS_SAMPLE_RATE_HZ);

        vs_pipeline_out_t out;
        if (vs_pipeline_process(&p, x, t_ms, &out) != 0) {
            fprintf(stderr, "pipeline error at window %d\n", w);
            return 3;
        }
        t_ms += out.next_period_ms;
        published += out.publish;
        const vs_record_t *r = &out.record;
        final_state = r->state;

        if (r->state >= VS_STATE_WARNING && sev == 0.0f && out.state_changed) false_alerts++;
        if (first_warning < 0 && r->state >= VS_STATE_WARNING && sev > 0.0f) {
            first_warning = w;
            sev_at_warning = sev;
        }
        if (first_alarm < 0 && r->state == VS_STATE_ALARM && sev > 0.0f) first_alarm = w;

        if (csv) {
            fprintf(csv, "%d,%.4f,%s,%.5f,%.5f,%.5f,%d", w, (double)sev, vs_health_state_name(r->state),
                    (double)r->score, (double)p.health.smoothed, (double)r->threshold, out.publish);
            for (int i = 0; i < VS_NUM_FEATURES; ++i) fprintf(csv, ",%.5f", (double)r->features.v[i]);
            fputc('\n', csv);
        }
        if (!o.quiet && (out.state_changed || w % 5 == 0 || w == o.windows - 1)) {
            printf("%4d  %4.2f  %-13s %6.3f  %5.2f  ", w, (double)sev, vs_health_state_name(r->state),
                   (double)r->score, (double)p.health.smoothed);
            bar(p.health.smoothed);
            printf("%s\n", out.state_changed ? "  <- state change" : "");
        }
    }
    if (csv) fclose(csv);

    printf("\nsummary: %d windows, %d published (%.0f%% of windows)\n", o.windows, published,
           100.0 * published / o.windows);
    printf("  site baseline RMS %.4f g, effective threshold %.4f\n", (double)p.health.baseline_rms,
           (double)p.health.threshold);
    printf("  false alerts on healthy windows: %d\n", false_alerts);
    if (o.fault != VS_FAULT_NONE) {
        if (first_warning >= 0)
            printf("  first WARNING at window %d (%d windows after onset, severity %.2f)\n", first_warning,
                   first_warning - FAULT_ONSET, (double)sev_at_warning);
        else
            printf("  no WARNING raised\n");
        if (first_alarm >= 0)
            printf("  first ALARM   at window %d (%d windows after onset)\n", first_alarm, first_alarm - FAULT_ONSET);
    }

    int rc = 0;
    if (o.expect_alarm && first_alarm < 0) {
        fprintf(stderr, "EXPECTATION FAILED: no alarm raised\n");
        rc = 1;
    }
    if (o.expect_normal && (false_alerts > 0 || final_state != VS_STATE_NORMAL)) {
        fprintf(stderr, "EXPECTATION FAILED: healthy machine left NORMAL\n");
        rc = 1;
    }
    return rc;
}
