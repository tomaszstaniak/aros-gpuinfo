/*
 * GPUInfo: the text report, built from the same rows as the window.
 */
#include "gpuinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct tb
{
    char *p;
    size_t len, cap;
    int ok;
};

static void add(struct tb *t, const char *s)
{
    size_t n = strlen(s);
    if (!t->ok)
        return;
    if (t->len + n + 1 > t->cap)
    {
        size_t cap = t->cap ? t->cap * 2 : 8192;
        char *np;
        while (cap < t->len + n + 1)
            cap *= 2;
        if (!(np = realloc(t->p, cap)))
        {
            t->ok = 0;
            return;
        }
        t->p = np;
        t->cap = cap;
    }
    memcpy(t->p + t->len, s, n + 1);
    t->len += n;
}

static void text_row(void *ud, const struct gi_row *r)
{
    struct tb *t = ud;
    char line[1024];
    const char *mark = r->severity >= 2 ? "! " : "  ";
    if (r->level == 0)
        snprintf(line, sizeof(line), "%s%s%s%s%s%s%s\n", mark, r->label, *r->value ? ": " : "", r->value,
                 *r->note ? "  [" : "", r->note, *r->note ? "]" : "");
    else if (!*r->label)
        snprintf(line, sizeof(line), "%s  %s\n", mark, r->value);
    else
        snprintf(line, sizeof(line), "%s  %-26s %s%s%s%s\n", mark, r->label, r->value,
                 *r->note ? "  (" : "", r->note, *r->note ? ")" : "");
    add(t, line);
}

char *gi_text_report(const gj *report, size_t *len)
{
    return gi_text_sections(report, 0, len);
}

char *gi_text_sections(const gj *report, unsigned long mask, size_t *len)
{
    struct tb t = { NULL, 0, 0, 1 };
    int s;
    char head[160];
    const gj *tool = gj_get(report, "tool"), *cap = gj_get(report, "capture");

    snprintf(head, sizeof(head), "GPUInfo report, %s %s (%s), captured %s\n",
             gj_get_s(tool, "name") ? gj_get_s(tool, "name") : "GPUInfo",
             gj_get_s(tool, "version") ? gj_get_s(tool, "version") : "?",
             gj_get_s(tool, "target") ? gj_get_s(tool, "target") : "?",
             gj_get_s(cap, "time") ? gj_get_s(cap, "time") : "at an unknown time");
    add(&t, head);
    add(&t, "Raw values are as the system reported them; missing values say why.\n");
    for (s = 0; s < GI_SEC_COUNT; s++)
    {
        const char *title = gi_section_title(s);
        size_t i, n = strlen(title);
        char under[64];
        if (!gi_section_present(report, s) || (mask && !(mask & (1ul << s))))
            continue;
        add(&t, "\n");
        add(&t, title);
        add(&t, "\n");
        for (i = 0; i < n && i + 1 < sizeof(under); i++)
            under[i] = '-';
        under[i] = 0;
        add(&t, under);
        add(&t, "\n");
        gi_view_section(report, s, text_row, &t);
    }
    if (!t.ok)
    {
        free(t.p);
        return NULL;
    }
    if (len)
        *len = t.len;
    return t.p;
}
