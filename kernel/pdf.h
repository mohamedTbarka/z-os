/* The text of a PDF, page by page (kernel/pdf.c). Text comes out in code
 * page 437, the characters Z draws: accented letters included. A line that
 * starts with 1 stands for an image, a line that starts with 2 is a heading. */

#ifndef PDF_H
#define PDF_H

typedef struct Pdf Pdf;

Pdf *pdf_open(const unsigned char *data, long n);      /* NULL: pdf_error() says why */
const char *pdf_error(void);
long pdf_pages(Pdf *p);
long pdf_text(Pdf *p, long page, unsigned char *out, long max);    /* page from 0 */
long pdf_info(Pdf *p, const char *key, unsigned char *out, long max);
void pdf_close(Pdf *p);
long pdf_utf8(const unsigned char *in, long n, unsigned char *out, long max);   /* text into code page 437 */

#endif
