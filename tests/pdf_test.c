/* The PDF reader on its own, as an ordinary Linux program.
 *   build/pdf_test file.pdf...   prints the text of every page, in UTF-8
 *   build/pdf_test               checks the documents of tests/pdf/ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../kernel/pdf.h"

void *kmalloc(unsigned long n) { return malloc(n); }
void kfree(void *p) { free(p); }

/* Code page 437 back to UTF-8, to read the result in a terminal. */
static const unsigned short cp437[128] = {
    0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
    0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xA2, 0xA3, 0xA5, 0x20A7, 0x192,
    0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0x2310, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
    0x3B1, 0xDF, 0x393, 0x3C0, 0x3A3, 0x3C3, 0xB5, 0x3C4, 0x3A6, 0x398, 0x3A9, 0x3B4, 0x221E, 0x3C6, 0x3B5, 0x2229,
    0x2261, 0xB1, 0x2265, 0x2264, 0x2320, 0x2321, 0xF7, 0x2248, 0xB0, 0x2219, 0xB7, 0x221A, 0x207F, 0xB2, 0x25A0, 0xA0,
};

static void utf8(char *out, size_t max, const unsigned char *s)
{
    size_t n = 0;
    for (; *s && n + 4 < max; s++) {
        unsigned u = *s;
        if (u == 1) { memcpy(out + n, "[", 1); n++; continue; }
        if (u == 2) { memcpy(out + n, "# ", 2); n += 2; continue; }
        if (u >= 128)
            u = cp437[u - 128];
        if (u < 0x80)
            out[n++] = u;
        else if (u < 0x800) {
            out[n++] = 0xC0 | u >> 6;
            out[n++] = 0x80 | (u & 63);
        } else {
            out[n++] = 0xE0 | u >> 12;
            out[n++] = 0x80 | (u >> 6 & 63);
            out[n++] = 0x80 | (u & 63);
        }
    }
    out[n] = 0;
}

static unsigned char *slurp(const char *path, long *n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(*n + 1);
    if (fread(b, 1, *n, f) != (size_t)*n) {
        fclose(f);
        free(b);
        return NULL;
    }
    fclose(f);
    return b;
}

static unsigned char page[1 << 20];
static char text[4 << 20];

/* All the pages of a document, in UTF-8; NULL and the reason if it fails. */
static const char *read_all(const char *path, int *pages)
{
    long n;
    unsigned char *data = slurp(path, &n);
    if (!data)
        return "cannot read the file";
    Pdf *p = pdf_open(data, n);
    if (!p) {
        free(data);
        return pdf_error();
    }
    *pages = pdf_pages(p);
    size_t at = 0;
    for (long i = 0; i < *pages; i++) {
        pdf_text(p, i, page, sizeof page);
        at += snprintf(text + at, sizeof text - at, "--- page %ld\n", i + 1);
        utf8(text + at, sizeof text - at, page);
        at += strlen(text + at);
        at += snprintf(text + at, sizeof text - at, "\n");
    }
    unsigned char title[256];
    if (pdf_info(p, "Title", title, sizeof title)) {
        char t[1024];
        utf8(t, sizeof t, title);
        at += snprintf(text + at, sizeof text - at, "--- title %s\n", t);
    }
    pdf_close(p);
    free(data);
    return NULL;
}

static int failed;

static void expect(const char *path, int pages, const char *const *words)
{
    int got = 0;
    const char *why = read_all(path, &got);
    if (why) {
        printf("FAIL %s: %s\n", path, why);
        failed++;
        return;
    }
    if (got != pages) {
        printf("FAIL %s: %d pages, expected %d\n", path, got, pages);
        failed++;
    }
    for (; *words; words++)
        if (!strstr(text, *words)) {
            printf("FAIL %s: no \"%s\" in\n%s\n", path, *words, text);
            failed++;
            return;
        }
    printf("ok   %s\n", path);
}

static void refuse(const char *path, const char *reason)
{
    int got;
    const char *why = read_all(path, &got);
    if (!why || !strstr(why, reason)) {
        printf("FAIL %s: expected \"%s\", got \"%s\"\n", path, reason, why ? why : "success");
        failed++;
        return;
    }
    printf("ok   %s (%s)\n", path, why);
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        for (int i = 1; i < argc; i++) {
            int pages = 0;
            const char *why = read_all(argv[i], &pages);
            if (why)
                printf("%s: %s\n", argv[i], why);
            else
                printf("%s: %d pages\n%s", argv[i], pages, text);
        }
        return 0;
    }
    static const char *const latex[] = {
        "# 1 Introduction à la lecture", "écrit en français", "« comme ceci »", "l'oeuvre",
        "Où est-ce que ça s'arrête ?", "20°C", "Élève, Ça va ? Noël", "--- page 2", "Fin du document.", 0};
    expect("tests/pdf/latex.pdf", 2, latex);
    static const char *const office[] = {
        "Le Grimoire de Test", "é è ê à ç ô ù û î ï ë â", "L'oeuvre, « entre guillemets »",
        "collent pas.", 0};
    expect("tests/pdf/office.pdf", 1, office);
    static const char *const hex[] = {"Le Grimoire de Test", "L'oeuvre", 0};
    expect("tests/pdf/hex.pdf", 1, hex);
    {
        static const unsigned char in[] = "D\xc3\xa9j\xc3\xa0 vu\r\n\xc2\xab \xc5\x93uvre \xc2\xbb \xe2\x80\x94 caf\xe9\r\n";
        unsigned char out[64];
        char back[128];
        pdf_utf8(in, sizeof in - 1, out, sizeof out);
        utf8(back, sizeof back, out);
        if (strcmp(back, "Déjà vu\n« oeuvre » -- café\n")) {
            printf("FAIL pdf_utf8: \"%s\"\n", back);
            failed++;
        } else {
            printf("ok   pdf_utf8\n");
        }
    }
    refuse("tests/pdf/sealed.pdf", "encrypted");
    refuse("tests/pdf_test.c", "not a PDF");
    refuse("tests/pdf/cut.pdf", "");
    /* Hostile files: a page tree whose nodes all point to the next one, eight
     * times over (8^20 paths), forms that draw each other fifty times over,
     * and a font named inside a form then used again after it. */
    refuse("tests/pdf/loop.pdf", "no pages");
    static const char *const storm[] = {"xxxxxxxxxx", 0};
    expect("tests/pdf/storm.pdf", 1, storm);
    static const char *const font[] = {"form", "page", 0};
    expect("tests/pdf/form-font.pdf", 1, font);
    printf(failed ? "%d failed\n" : "all passed\n", failed);
    return failed != 0;
}
