/* Pure C17 Pluggable Document Extractor Registry (`src/core/rosie_doc_extract.{h,c}`).
 *
 * Uses battle-tested, MIT-compatible libraries (zero hand-rolled fragile parsers!):
 *   - Markdown (`.md`)                    : `md4c` (MIT CommonMark + GFM AST -> exact H1..H6 TOC)
 *   - Office (`.docx/.xlsx/.pptx/.odt`)   : `miniz` (MIT ZIP) + `yxml` (MIT streaming SAX XML)
 *   - PDF (`.pdf`)                        : Process-isolated pluggable backend (`pdftotext`/`pdfinfo`
 *                                           or custom `RosieDocExtractor` plugin e.g. PDFium)
 *   - Images (`.png/.jpg/.webp/.bmp`)     : Pluggable callback into Rosie's existing `PP-OCRv4` / VLM
 *   - Plain text / code                   : Direct UTF-8 pass-through with safe validation
 *   - Unsupported binaries                : Marked `metadata_only = true` (stored safely, never lost!)
 */
#ifndef ROSIE_CORE_DOC_EXTRACT_H
#define ROSIE_CORE_DOC_EXTRACT_H

#include "core/rosie_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char  title[192];
    int   level;       /* 1..6 */
    int   parent_idx;  /* -1 = root, else 0-based index into parent RosieExtractedDoc.sections[] */
    int   page_start;
    int   page_end;
    char *body;        /* Heap-owned UTF-8 section text (freed by rosie_extracted_doc_clear) */
} RosieDocSection;

typedef struct {
    char            *full_markdown; /* Heap-owned clean Markdown for reader UIs */
    RosieDocSection *sections;      /* Deterministic hierarchical TOC tree */
    size_t           n_sections;
    bool             metadata_only; /* True if binary format has no text extractor (still stored!) */
    char             error[192];
} RosieExtractedDoc;

void rosie_extracted_doc_init(RosieExtractedDoc *doc);
void rosie_extracted_doc_clear(RosieExtractedDoc *doc);

/* Optional callback hooking image files into Rosie's existing C17 PP-OCRv4 / VLM pipeline.
 * Must write heap-allocated UTF-8 text to `*out_text` (caller frees with `free()`). */
typedef bool (*RosieImageOcrFn)(void *ctx,
                                const uint8_t *img_bytes,
                                size_t img_len,
                                const char *mime,
                                char **out_text);

/* Open/Closed custom extractor plugin hook (e.g., PDFium or domain-specific parsers). */
typedef struct {
    const char *name;
    bool (*can_handle)(const char *filename, const char *mime);
    bool (*extract)(void *ctx,
                    const char *filename,
                    const char *mime,
                    const uint8_t *bytes,
                    size_t len,
                    RosieExtractedDoc *out);
    void *ctx;
} RosieDocExtractorPlugin;

#define ROSIE_DOC_MAX_PLUGINS 8

typedef struct {
    RosieDocExtractorPlugin plugins[ROSIE_DOC_MAX_PLUGINS];
    size_t                  n_plugins;
    RosieImageOcrFn         image_ocr_fn;
    void                   *image_ocr_ctx;
    bool                    enable_pdf_cli; /* Out-of-process `pdftotext` adapter (default true) */
} RosieDocExtractorRegistry;

void rosie_doc_extractor_init(RosieDocExtractorRegistry *reg);
bool rosie_doc_extractor_register(RosieDocExtractorRegistry *reg, const RosieDocExtractorPlugin *plugin);
void rosie_doc_extractor_set_image_ocr(RosieDocExtractorRegistry *reg, RosieImageOcrFn fn, void *ctx);

/* Detect a canonical MIME type from filename extension (always returns a non-NULL static string). */
const char *rosie_doc_guess_mime(const char *filename);

/* Extract clean Markdown + deterministic TOC tree from `bytes[0..len]` using the matching library.
 * Returns true if extraction succeeded (or gracefully marked `metadata_only = true`);
 * returns false ONLY on genuine corruption/parse failure (sets `out->error`). */
bool rosie_doc_extract(const RosieDocExtractorRegistry *reg,
                       const char *filename,
                       const char *mime_opt,
                       const uint8_t *bytes,
                       size_t len,
                       RosieExtractedDoc *out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_DOC_EXTRACT_H */
