#ifndef NUVIO_SUBS_H
#define NUVIO_SUBS_H

/* Subtitles from Stremio subtitle add-ons: the track list, and SRT / WebVTT cues. */
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *id, *url, *lang, *addon;
} SubTrack;

typedef struct {
    uint32_t start_ms, end_ms;
    char *text;      /* UTF-8, tags removed, lines joined with '\n' */
} SubCue;

/* {"subtitles":[{"id","url","lang"}]} -> tracks (appended to *out). Returns the new total. */
int subs_parse_list(const char *json, size_t len, const char *addon, SubTrack **out, int count);
void subs_free_list(SubTrack *t, int n);

/* SRT or WebVTT text (UTF-8 or Latin-1/CP1252) -> cues sorted by start. Returns count (0 = none). */
int subs_parse_cues(const char *text, size_t len, SubCue **out);
void subs_free_cues(SubCue *c, int n);
/* Cue showing at ms, or NULL. */
const SubCue *subs_at(const SubCue *c, int n, uint64_t ms);

/* "eng" / "en" / "pt-br" -> "English" / ... (NULL when unknown) */
const char *subs_lang_name(const char *code);

#endif
