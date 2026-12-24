/*
 * GPUInfo: what a display says about itself in its EDID.
 *
 * Knows nothing about AROS: bytes go in, facts come out, each with a group,
 * a label and a text. The text view, the JSON report and the comparison of
 * two displays are all made from the same facts.
 */
#ifndef GPUINFO_EDID_H
#define GPUINFO_EDID_H

#include <stddef.h>

#define EDID_BLOCK 128
#define EDID_MAX   (256 * EDID_BLOCK)

/* 1 when data begins with an EDID header and has at least one whole block;
   else 0 and the reason. A wrong checksum is a fact, not an error. */
int edid_check(const unsigned char *data, size_t len, char *err, size_t errlen);

/* key: stable, for programs ("monitor.name"); label and value: for people */
typedef void (*edid_fact)(void *user, const char *key, const char *group, const char *label, const char *value);
/* The serial number names one single monitor, so it comes only with serial != 0;
   without it, a fact says that there is one */
void edid_facts(const unsigned char *data, size_t len, int serial, edid_fact put, void *user);

/* Texts, malloc'd; NULL: no memory */
char *edid_text(const unsigned char *data, size_t len, int serial);
/* Only what differs; *differences: how many facts */
char *edid_compare(const unsigned char *a, size_t alen, const char *aname, const unsigned char *b, size_t blen,
                   const char *bname, int serial, int *differences);

#endif
