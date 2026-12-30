/* Pure C17 Pluggable Document Extractor Registry implementation.
 *
 * Delegates real parsing to MIT-licensed vendored libraries (`md4c`, `miniz`, `yxml`) and
 * out-of-process CLI / pluggable hooks for PDF and Image OCR — zero fragile hand-rolled parsers.
 */
#ifndef _WIN32
  #ifndef _POSIX_C_SOURCE
    #define _POSIX_C_SOURCE 200809L
  #endif
#else
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
#endif

#include "core/rosie_doc_extract.h"

#include <md4c.h>
#include <miniz.h>
#include <yxml.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <windows.h>
#else
  #include <sys/wait.h>
  #include <unistd.h>
#endif

#define ROSIE_DOC_MAX_SECTIONS   512u
#define ROSIE_DOC_MAX_XML_BYTES  (16u * 1024u * 1024u)
#define ROSIE_DOC_MAX_OUT_BYTES  (8u * 1024u * 1024u)

void rosie_extracted_doc_init(RosieExtractedDoc *doc) {
    if (!doc) return;
    memset(doc, 0, sizeof(*doc));
}

void rosie_extracted_doc_clear(RosieExtractedDoc *doc) {
    if (!doc) return;
    free(doc->full_markdown);
    if (doc->sections) {
        for (size_t i = 0u; i < doc->n_sections; i++) {
            free(doc->sections[i].body);
        }
        free(doc->sections);
    }
    memset(doc, 0, sizeof(*doc));
}

void rosie_doc_extractor_init(RosieDocExtractorRegistry *reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
    reg->enable_pdf_cli = true;
}

bool rosie_doc_extractor_register(RosieDocExtractorRegistry *reg, const RosieDocExtractorPlugin *plugin) {
    if (!reg || !plugin || !plugin->can_handle || !plugin->extract) return false;
    if (reg->n_plugins >= ROSIE_DOC_MAX_PLUGINS) return false;
    reg->plugins[reg->n_plugins++] = *plugin;
    return true;
}

void rosie_doc_extractor_set_image_ocr(RosieDocExtractorRegistry *reg, RosieImageOcrFn fn, void *ctx) {
    if (!reg) return;
    reg->image_ocr_fn  = fn;
    reg->image_ocr_ctx = ctx;
}

static bool has_ext_ci(const char *filename, const char *ext) {
    if (!filename || !ext) return false;
    return rosie_str_ends_with_ci(filename, ext);
}

const char *rosie_doc_guess_mime(const char *filename) {
    if (!filename || !*filename) return "application/octet-stream";
    if (has_ext_ci(filename, ".md") || has_ext_ci(filename, ".markdown")) return "text/markdown";
    if (has_ext_ci(filename, ".txt") || has_ext_ci(filename, ".log")) return "text/plain";
    if (has_ext_ci(filename, ".json")) return "application/json";
    if (has_ext_ci(filename, ".toml")) return "application/toml";
    if (has_ext_ci(filename, ".yaml") || has_ext_ci(filename, ".yml")) return "application/yaml";
    if (has_ext_ci(filename, ".csv")) return "text/csv";
    if (has_ext_ci(filename, ".pdf")) return "application/pdf";
    if (has_ext_ci(filename, ".docx")) return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    if (has_ext_ci(filename, ".xlsx")) return "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
    if (has_ext_ci(filename, ".pptx")) return "application/vnd.openxmlformats-officedocument.presentationml.presentation";
    if (has_ext_ci(filename, ".odt")) return "application/vnd.oasis.opendocument.text";
    if (has_ext_ci(filename, ".png")) return "image/png";
    if (has_ext_ci(filename, ".jpg") || has_ext_ci(filename, ".jpeg")) return "image/jpeg";
    if (has_ext_ci(filename, ".webp")) return "image/webp";
    if (has_ext_ci(filename, ".bmp")) return "image/bmp";
    if (has_ext_ci(filename, ".c") || has_ext_ci(filename, ".h") ||
        has_ext_ci(filename, ".cpp") || has_ext_ci(filename, ".hpp") ||
        has_ext_ci(filename, ".py") || has_ext_ci(filename, ".js") ||
        has_ext_ci(filename, ".ts") || has_ext_ci(filename, ".rs") ||
        has_ext_ci(filename, ".go") || has_ext_ci(filename, ".kt") ||
        has_ext_ci(filename, ".java") || has_ext_ci(filename, ".sh") ||
        has_ext_ci(filename, ".sql") || has_ext_ci(filename, ".xml") ||
        has_ext_ci(filename, ".html") || has_ext_ci(filename, ".css")) {
        return "text/plain";
    }
    return "application/octet-stream";
}

/* ---------- Shared Section Builder Helpers ---------- */

static int doc_push_section(RosieExtractedDoc *doc,
                            const char *title,
                            int level,
                            int parent_idx,
                            int page_start,
                            int page_end,
                            const char *body_text) {
    if (!doc || doc->n_sections >= ROSIE_DOC_MAX_SECTIONS) return -1;
    RosieDocSection *arr = (RosieDocSection *)realloc(
        doc->sections, (doc->n_sections + 1u) * sizeof(RosieDocSection));
    if (!arr) return -1;
    doc->sections = arr;

    size_t idx = doc->n_sections++;
    RosieDocSection *s = &doc->sections[idx];
    memset(s, 0, sizeof(*s));
    rosie_strlcpy(s->title, (title && *title) ? title : "Section", sizeof(s->title));
    s->level      = (level < 1) ? 1 : (level > 6 ? 6 : level);
    s->parent_idx = parent_idx;
    s->page_start = page_start;
    s->page_end   = page_end;
    s->body       = rosie_strdup(body_text ? body_text : "");
    return (int)idx;
}

static bool bytes_are_valid_text(const uint8_t *buf, size_t len) {
    if (!buf) return false;
    size_t check = len < 4096u ? len : 4096u;
    for (size_t i = 0u; i < check; i++) {
        if (buf[i] == 0u) return false;
    }
    return true;
}

/* ---------- 1. Markdown AST & TOC Extractor (via vendored MIT `md4c`) ---------- */

typedef struct {
    RosieExtractedDoc *doc;
    bool               in_heading;
    int                heading_level;
    RosieStr           heading_buf;
    RosieStr           body_buf;
    int                cur_section_idx;
    int                level_stack[7]; /* level 1..6 -> latest section index */
} Md4cWalkCtx;

static void md4c_flush_current_body(Md4cWalkCtx *ctx) {
    if (!ctx || !ctx->doc) return;
    if (ctx->body_buf.len == 0u) return;
    char *trimmed = rosie_str_take(&ctx->body_buf);
    if (!trimmed) return;
    rosie_str_trim_inplace(trimmed);
    if (trimmed[0] != '\0') {
        if (ctx->cur_section_idx < 0) {
            ctx->cur_section_idx = doc_push_section(ctx->doc, "Overview", 1, -1, 0, 0, trimmed);
        } else {
            RosieDocSection *s = &ctx->doc->sections[ctx->cur_section_idx];
            if (!s->body || !s->body[0]) {
                free(s->body);
                s->body = trimmed;
                trimmed = NULL;
            } else {
                char *joined = rosie_asprintf("%s\n\n%s", s->body, trimmed);
                if (joined) {
                    free(s->body);
                    s->body = joined;
                }
            }
        }
    }
    free(trimmed);
    rosie_str_init(&ctx->body_buf, 256u);
}

static int md4c_on_enter_block(MD_BLOCKTYPE type, void *detail, void *userdata) {
    Md4cWalkCtx *ctx = (Md4cWalkCtx *)userdata;
    if (type == MD_BLOCK_H && detail) {
        md4c_flush_current_body(ctx);
        const MD_BLOCK_H_DETAIL *hd = (const MD_BLOCK_H_DETAIL *)detail;
        ctx->in_heading    = true;
        ctx->heading_level = (int)hd->level;
        if (ctx->heading_level < 1) ctx->heading_level = 1;
        if (ctx->heading_level > 6) ctx->heading_level = 6;
        ctx->heading_buf.len = 0u;
        if (ctx->heading_buf.data) ctx->heading_buf.data[0] = '\0';
    } else if (type == MD_BLOCK_LI) {
        if (ctx->body_buf.len > 0u) (void)rosie_str_append_char(&ctx->body_buf, '\n');
        (void)rosie_str_append(&ctx->body_buf, "- ");
    } else if (type == MD_BLOCK_TR) {
        if (ctx->body_buf.len > 0u) (void)rosie_str_append_char(&ctx->body_buf, '\n');
    } else if (type == MD_BLOCK_TD || type == MD_BLOCK_TH) {
        (void)rosie_str_append(&ctx->body_buf, " | ");
    }
    return 0;
}

static int md4c_on_leave_block(MD_BLOCKTYPE type, void *detail, void *userdata) {
    (void)detail;
    Md4cWalkCtx *ctx = (Md4cWalkCtx *)userdata;
    if (type == MD_BLOCK_H) {
        ctx->in_heading = false;
        char *title = rosie_str_take(&ctx->heading_buf);
        rosie_str_init(&ctx->heading_buf, 64u);
        if (title) {
            rosie_str_trim_inplace(title);
            int parent = -1;
            for (int lv = ctx->heading_level - 1; lv >= 1; lv--) {
                if (ctx->level_stack[lv] >= 0) {
                    parent = ctx->level_stack[lv];
                    break;
                }
            }
            int idx = doc_push_section(ctx->doc, title, ctx->heading_level, parent, 0, 0, "");
            if (idx >= 0) {
                ctx->cur_section_idx = idx;
                ctx->level_stack[ctx->heading_level] = idx;
                for (int lv = ctx->heading_level + 1; lv <= 6; lv++) {
                    ctx->level_stack[lv] = -1;
                }
            }
            free(title);
        }
    } else if (type == MD_BLOCK_P || type == MD_BLOCK_CODE || type == MD_BLOCK_QUOTE || type == MD_BLOCK_TABLE) {
        if (ctx->body_buf.len > 0u) (void)rosie_str_append(&ctx->body_buf, "\n\n");
    }
    return 0;
}

static int md4c_on_enter_span(MD_SPANTYPE type, void *detail, void *userdata) {
    (void)type; (void)detail; (void)userdata;
    return 0;
}

static int md4c_on_leave_span(MD_SPANTYPE type, void *detail, void *userdata) {
    (void)type; (void)detail; (void)userdata;
    return 0;
}

static int md4c_on_text(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata) {
    Md4cWalkCtx *ctx = (Md4cWalkCtx *)userdata;
    if (!text || size == 0u) return 0;
    if (ctx->in_heading) {
        if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR) {
            (void)rosie_str_append_char(&ctx->heading_buf, ' ');
        } else {
            (void)rosie_str_append_len(&ctx->heading_buf, text, (size_t)size);
        }
    } else {
        if (ctx->body_buf.len + (size_t)size > ROSIE_DOC_MAX_OUT_BYTES) return 0;
        if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR) {
            (void)rosie_str_append_char(&ctx->body_buf, '\n');
        } else {
            (void)rosie_str_append_len(&ctx->body_buf, text, (size_t)size);
        }
    }
    return 0;
}

static bool extract_markdown_md4c(const uint8_t *bytes, size_t len, RosieExtractedDoc *out) {
    if (!bytes || !out) return false;
    Md4cWalkCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.doc             = out;
    ctx.cur_section_idx = -1;
    for (int i = 0; i <= 6; i++) ctx.level_stack[i] = -1;
    rosie_str_init(&ctx.heading_buf, 64u);
    rosie_str_init(&ctx.body_buf, 512u);

    MD_PARSER parser;
    memset(&parser, 0, sizeof(parser));
    parser.abi_version = 0;
    parser.flags       = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS;
    parser.enter_block = md4c_on_enter_block;
    parser.leave_block = md4c_on_leave_block;
    parser.enter_span  = md4c_on_enter_span;
    parser.leave_span  = md4c_on_leave_span;
    parser.text        = md4c_on_text;

    int rc = md_parse((const MD_CHAR *)bytes, (MD_SIZE)len, &parser, &ctx);
    md4c_flush_current_body(&ctx);
    rosie_str_clear(&ctx.heading_buf);
    rosie_str_clear(&ctx.body_buf);

    if (rc != 0) {
        rosie_strlcpy(out->error, "md4c failed to parse markdown", sizeof(out->error));
        return false;
    }

    out->full_markdown = rosie_strndup((const char *)bytes, len);
    if (out->n_sections == 0u && out->full_markdown && out->full_markdown[0]) {
        (void)doc_push_section(out, "Document", 1, -1, 0, 0, out->full_markdown);
    }
    return true;
}

/* ---------- 2. Plain Text / Source Code Extractor ---------- */

static bool extract_plain_text(const char *filename, const uint8_t *bytes, size_t len, RosieExtractedDoc *out) {
    if (!bytes || !out) return false;
    if (!bytes_are_valid_text(bytes, len)) {
        out->metadata_only = true;
        return true;
    }
    size_t use_len = len > ROSIE_DOC_MAX_OUT_BYTES ? ROSIE_DOC_MAX_OUT_BYTES : len;
    out->full_markdown = rosie_strndup((const char *)bytes, use_len);
    if (!out->full_markdown) return false;
    const char *base = filename ? strrchr(filename, '/') : NULL;
    const char *title = base ? (base + 1) : (filename && *filename ? filename : "Text");
    (void)doc_push_section(out, title, 1, -1, 0, 0, out->full_markdown);
    return true;
}

/* ---------- 3. OOXML / ODF Extractor (via vendored MIT `miniz` + `yxml`) ---------- */

static bool ooxml_parse_docx_xml(const char *xml, size_t xml_len, RosieExtractedDoc *out) {
    yxml_t x;
    char stack_buf[4096];
    yxml_init(&x, stack_buf, sizeof(stack_buf));

    RosieStr md;
    RosieStr para;
    RosieStr style_val;
    RosieStr cur_sec_body;
    rosie_str_init(&md, 1024u);
    rosie_str_init(&para, 256u);
    rosie_str_init(&style_val, 32u);
    rosie_str_init(&cur_sec_body, 512u);

    bool in_text = false;
    bool in_pstyle_val = false;
    int  heading_level = 0;
    int  cur_sec_idx = -1;
    int  level_stack[7] = { -1, -1, -1, -1, -1, -1, -1 };

    for (size_t i = 0u; i < xml_len; i++) {
        yxml_ret_t r = yxml_parse(&x, (int)(unsigned char)xml[i]);
        if (r < 0) break;

        if (r == YXML_ELEMSTART) {
            if (strcmp(x.elem, "w:p") == 0) {
                para.len = 0u;
                if (para.data) para.data[0] = '\0';
                heading_level = 0;
            } else if (strcmp(x.elem, "w:t") == 0) {
                in_text = true;
            } else if (strcmp(x.elem, "w:tab") == 0) {
                (void)rosie_str_append_char(&para, '\t');
            } else if (strcmp(x.elem, "w:br") == 0) {
                (void)rosie_str_append_char(&para, '\n');
            }
        } else if (r == YXML_ATTRSTART) {
            if (strcmp(x.elem, "w:pStyle") == 0 && strcmp(x.attr, "w:val") == 0) {
                in_pstyle_val = true;
                style_val.len = 0u;
                if (style_val.data) style_val.data[0] = '\0';
            }
        } else if (r == YXML_ATTRVAL && in_pstyle_val) {
            (void)rosie_str_append(&style_val, x.data);
        } else if (r == YXML_ATTREND && in_pstyle_val) {
            in_pstyle_val = false;
            if (style_val.data) {
                if (rosie_str_starts_with_ci(style_val.data, "Heading") &&
                    isdigit((unsigned char)style_val.data[7])) {
                    heading_level = style_val.data[7] - '0';
                    if (heading_level < 1) heading_level = 1;
                    if (heading_level > 6) heading_level = 6;
                } else if (rosie_str_ieq(style_val.data, "Title")) {
                    heading_level = 1;
                }
            }
        } else if (r == YXML_CONTENT && in_text) {
            if (para.len < ROSIE_DOC_MAX_OUT_BYTES) {
                (void)rosie_str_append(&para, x.data);
            }
        } else if (r == YXML_ELEMEND) {
            if (strcmp(x.elem, "w:t") == 0) {
                in_text = false;
            } else if (strcmp(x.elem, "w:p") == 0) {
                if (para.data) rosie_str_trim_inplace(para.data);
                if (para.data && para.data[0]) {
                    if (heading_level > 0) {
                        /* Flush previous section body */
                        if (cur_sec_body.len > 0u) {
                            if (cur_sec_idx < 0) {
                                cur_sec_idx = doc_push_section(out, "Overview", 1, -1, 0, 0, cur_sec_body.data);
                            } else {
                                free(out->sections[cur_sec_idx].body);
                                out->sections[cur_sec_idx].body = rosie_strdup(cur_sec_body.data);
                            }
                            cur_sec_body.len = 0u;
                            if (cur_sec_body.data) cur_sec_body.data[0] = '\0';
                        }
                        int parent = -1;
                        for (int lv = heading_level - 1; lv >= 1; lv--) {
                            if (level_stack[lv] >= 0) { parent = level_stack[lv]; break; }
                        }
                        cur_sec_idx = doc_push_section(out, para.data, heading_level, parent, 0, 0, "");
                        if (cur_sec_idx >= 0) {
                            level_stack[heading_level] = cur_sec_idx;
                            for (int lv = heading_level + 1; lv <= 6; lv++) level_stack[lv] = -1;
                        }
                        for (int h = 0; h < heading_level; h++) (void)rosie_str_append_char(&md, '#');
                        (void)rosie_str_append_fmt(&md, " %s\n\n", para.data);
                    } else {
                        if (cur_sec_body.len > 0u) (void)rosie_str_append(&cur_sec_body, "\n\n");
                        (void)rosie_str_append(&cur_sec_body, para.data);
                        (void)rosie_str_append_fmt(&md, "%s\n\n", para.data);
                    }
                }
            }
        }
    }

    if (cur_sec_body.len > 0u) {
        if (cur_sec_idx < 0) {
            (void)doc_push_section(out, "Document", 1, -1, 0, 0, cur_sec_body.data);
        } else {
            free(out->sections[cur_sec_idx].body);
            out->sections[cur_sec_idx].body = rosie_strdup(cur_sec_body.data);
        }
    }

    out->full_markdown = rosie_str_take(&md);
    rosie_str_clear(&para);
    rosie_str_clear(&style_val);
    rosie_str_clear(&cur_sec_body);
    return out->full_markdown != NULL;
}

static bool ooxml_parse_simple_text_xml(const char *xml, size_t xml_len,
                                        const char *text_tag,
                                        const char *para_tag,
                                        RosieStr *out_text) {
    yxml_t x;
    char stack_buf[4096];
    yxml_init(&x, stack_buf, sizeof(stack_buf));

    bool in_t = false;
    RosieStr line;
    rosie_str_init(&line, 128u);

    for (size_t i = 0u; i < xml_len; i++) {
        yxml_ret_t r = yxml_parse(&x, (int)(unsigned char)xml[i]);
        if (r < 0) break;
        if (r == YXML_ELEMSTART) {
            if (strcmp(x.elem, text_tag) == 0) in_t = true;
            else if (strcmp(x.elem, para_tag) == 0) {
                line.len = 0u;
                if (line.data) line.data[0] = '\0';
            }
        } else if (r == YXML_CONTENT && in_t) {
            (void)rosie_str_append(&line, x.data);
        } else if (r == YXML_ELEMEND) {
            if (strcmp(x.elem, text_tag) == 0) {
                in_t = false;
                if (line.len > 0u) (void)rosie_str_append_char(&line, ' ');
            } else if (strcmp(x.elem, para_tag) == 0) {
                if (line.data) rosie_str_trim_inplace(line.data);
                if (line.data && line.data[0]) {
                    if (out_text->len > 0u) (void)rosie_str_append_char(out_text, '\n');
                    (void)rosie_str_append(out_text, line.data);
                }
            }
        }
    }
    rosie_str_clear(&line);
    return true;
}

static bool extract_ooxml_zip(const char *filename, const uint8_t *bytes, size_t len, RosieExtractedDoc *out) {
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, bytes, len, 0)) {
        rosie_strlcpy(out->error, "Corrupted or invalid ZIP/OOXML container", sizeof(out->error));
        return false;
    }

    bool ok = false;
    if (has_ext_ci(filename, ".docx")) {
        size_t sz = 0u;
        void *xml = mz_zip_reader_extract_file_to_heap(&zip, "word/document.xml", &sz, 0);
        if (!xml || sz > ROSIE_DOC_MAX_XML_BYTES) {
            mz_free(xml);
            mz_zip_reader_end(&zip);
            rosie_strlcpy(out->error, "Missing or oversized word/document.xml", sizeof(out->error));
            return false;
        }
        ok = ooxml_parse_docx_xml((const char *)xml, sz, out);
        mz_free(xml);
    } else if (has_ext_ci(filename, ".odt")) {
        size_t sz = 0u;
        void *xml = mz_zip_reader_extract_file_to_heap(&zip, "content.xml", &sz, 0);
        if (!xml || sz > ROSIE_DOC_MAX_XML_BYTES) {
            mz_free(xml);
            mz_zip_reader_end(&zip);
            rosie_strlcpy(out->error, "Missing or oversized ODT content.xml", sizeof(out->error));
            return false;
        }
        RosieStr txt;
        rosie_str_init(&txt, 512u);
        ok = ooxml_parse_simple_text_xml((const char *)xml, sz, "text:p", "text:p", &txt);
        mz_free(xml);
        out->full_markdown = rosie_str_take(&txt);
        if (out->full_markdown && out->full_markdown[0]) {
            (void)doc_push_section(out, "Document", 1, -1, 0, 0, out->full_markdown);
        }
    } else if (has_ext_ci(filename, ".pptx")) {
        RosieStr md;
        rosie_str_init(&md, 1024u);
        int slide_no = 1;
        for (int s = 1; s <= 128; s++) {
            char entry[64];
            snprintf(entry, sizeof(entry), "ppt/slides/slide%d.xml", s);
            size_t sz = 0u;
            void *xml = mz_zip_reader_extract_file_to_heap(&zip, entry, &sz, 0);
            if (!xml) continue;
            if (sz <= ROSIE_DOC_MAX_XML_BYTES) {
                RosieStr stxt;
                rosie_str_init(&stxt, 256u);
                (void)ooxml_parse_simple_text_xml((const char *)xml, sz, "a:t", "a:p", &stxt);
                char stitle[48];
                snprintf(stitle, sizeof(stitle), "Slide %d", slide_no);
                (void)doc_push_section(out, stitle, 1, -1, slide_no, slide_no, stxt.data ? stxt.data : "");
                (void)rosie_str_append_fmt(&md, "## %s\n\n%s\n\n", stitle, stxt.data ? stxt.data : "");
                rosie_str_clear(&stxt);
                slide_no++;
            }
            mz_free(xml);
        }
        out->full_markdown = rosie_str_take(&md);
        ok = (slide_no > 1);
        if (!ok) rosie_strlcpy(out->error, "No readable slides found in PPTX", sizeof(out->error));
    } else if (has_ext_ci(filename, ".xlsx")) {
        /* Read sharedStrings.xml into an indexable table, then stream each worksheet cleanly. */
        RosieVec shared;
        rosie_vec_init(&shared, free);
        size_t ssz = 0u;
        void *sxml = mz_zip_reader_extract_file_to_heap(&zip, "xl/sharedStrings.xml", &ssz, 0);
        if (sxml && ssz <= ROSIE_DOC_MAX_XML_BYTES) {
            yxml_t x;
            char sbuf[4096];
            yxml_init(&x, sbuf, sizeof(sbuf));
            bool in_t = false;
            RosieStr item;
            rosie_str_init(&item, 64u);
            for (size_t i = 0u; i < ssz; i++) {
                yxml_ret_t r = yxml_parse(&x, (int)(unsigned char)((const char *)sxml)[i]);
                if (r < 0) break;
                if (r == YXML_ELEMSTART && strcmp(x.elem, "si") == 0) {
                    item.len = 0u;
                    if (item.data) item.data[0] = '\0';
                } else if (r == YXML_ELEMSTART && strcmp(x.elem, "t") == 0) {
                    in_t = true;
                } else if (r == YXML_CONTENT && in_t) {
                    (void)rosie_str_append(&item, x.data);
                } else if (r == YXML_ELEMEND && strcmp(x.elem, "t") == 0) {
                    in_t = false;
                } else if (r == YXML_ELEMEND && strcmp(x.elem, "si") == 0) {
                    (void)rosie_vec_push(&shared, rosie_strdup(item.data ? item.data : ""));
                }
            }
            rosie_str_clear(&item);
        }
        mz_free(sxml);

        RosieStr md;
        rosie_str_init(&md, 1024u);
        int found = 0;
        for (int sh = 1; sh <= 64; sh++) {
            char entry[64];
            snprintf(entry, sizeof(entry), "xl/worksheets/sheet%d.xml", sh);
            size_t sz = 0u;
            void *xml = mz_zip_reader_extract_file_to_heap(&zip, entry, &sz, 0);
            if (!xml) continue;
            if (sz <= ROSIE_DOC_MAX_XML_BYTES) {
                yxml_t x;
                char sbuf[4096];
                yxml_init(&x, sbuf, sizeof(sbuf));
                RosieStr sheet_txt, row_txt, cell_val, cell_type;
                rosie_str_init(&sheet_txt, 512u);
                rosie_str_init(&row_txt, 128u);
                rosie_str_init(&cell_val, 64u);
                rosie_str_init(&cell_type, 16u);
                bool in_v = false, in_t_inline = false, in_c_type = false;

                for (size_t i = 0u; i < sz; i++) {
                    yxml_ret_t r = yxml_parse(&x, (int)(unsigned char)((const char *)xml)[i]);
                    if (r < 0) break;
                    if (r == YXML_ELEMSTART) {
                        if (strcmp(x.elem, "row") == 0) {
                            row_txt.len = 0u;
                            if (row_txt.data) row_txt.data[0] = '\0';
                        } else if (strcmp(x.elem, "c") == 0) {
                            cell_val.len = 0u;
                            cell_type.len = 0u;
                            if (cell_val.data) cell_val.data[0] = '\0';
                            if (cell_type.data) cell_type.data[0] = '\0';
                        } else if (strcmp(x.elem, "v") == 0) {
                            in_v = true;
                        } else if (strcmp(x.elem, "t") == 0) {
                            in_t_inline = true;
                        }
                    } else if (r == YXML_ATTRSTART && strcmp(x.elem, "c") == 0 && strcmp(x.attr, "t") == 0) {
                        in_c_type = true;
                    } else if (r == YXML_ATTRVAL && in_c_type) {
                        (void)rosie_str_append(&cell_type, x.data);
                    } else if (r == YXML_ATTREND && in_c_type) {
                        in_c_type = false;
                    } else if (r == YXML_CONTENT && (in_v || in_t_inline)) {
                        (void)rosie_str_append(&cell_val, x.data);
                    } else if (r == YXML_ELEMEND) {
                        if (strcmp(x.elem, "v") == 0) in_v = false;
                        else if (strcmp(x.elem, "t") == 0) in_t_inline = false;
                        else if (strcmp(x.elem, "c") == 0 && cell_val.data && cell_val.data[0]) {
                            const char *resolved = cell_val.data;
                            if (cell_type.data && strcmp(cell_type.data, "s") == 0) {
                                long idx = strtol(cell_val.data, NULL, 10);
                                if (idx >= 0 && (size_t)idx < shared.len) {
                                    resolved = (const char *)shared.items[(size_t)idx];
                                }
                            }
                            if (row_txt.len > 0u) (void)rosie_str_append(&row_txt, " | ");
                            (void)rosie_str_append(&row_txt, resolved);
                        } else if (strcmp(x.elem, "row") == 0 && row_txt.len > 0u) {
                            (void)rosie_str_append_fmt(&sheet_txt, "%s\n", row_txt.data);
                        }
                    }
                }
                char stitle[48];
                snprintf(stitle, sizeof(stitle), "Sheet %d", sh);
                (void)doc_push_section(out, stitle, 1, -1, sh, sh, sheet_txt.data ? sheet_txt.data : "");
                (void)rosie_str_append_fmt(&md, "## %s\n\n%s\n", stitle, sheet_txt.data ? sheet_txt.data : "");
                rosie_str_clear(&sheet_txt);
                rosie_str_clear(&row_txt);
                rosie_str_clear(&cell_val);
                rosie_str_clear(&cell_type);
                found++;
            }
            mz_free(xml);
        }
        rosie_vec_clear(&shared);
        out->full_markdown = rosie_str_take(&md);
        ok = (found > 0);
        if (!ok) rosie_strlcpy(out->error, "No readable worksheets found in XLSX", sizeof(out->error));
    }

    mz_zip_reader_end(&zip);
    return ok;
}

/* ---------- 4. Out-of-Process PDF Extractor (`pdftotext` subprocess adapter) ---------- */

static bool extract_pdf_cli(const uint8_t *bytes, size_t len, RosieExtractedDoc *out) {
#ifdef _WIN32
    (void)bytes; (void)len;
    /* On Windows without a registered PDFium plugin, degrade gracefully to metadata_only. */
    out->metadata_only = true;
    return true;
#else
    char tmp_in[] = "/tmp/rosie_pdf_XXXXXX";
    int fd = mkstemp(tmp_in);
    if (fd < 0) {
        rosie_strlcpy(out->error, "Failed to create temporary PDF staging file", sizeof(out->error));
        return false;
    }
    size_t written = 0u;
    while (written < len) {
        ssize_t n = write(fd, bytes + written, len - written);
        if (n <= 0) {
            close(fd);
            unlink(tmp_in);
            rosie_strlcpy(out->error, "Failed writing temporary PDF", sizeof(out->error));
            return false;
        }
        written += (size_t)n;
    }
    close(fd);

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        unlink(tmp_in);
        rosie_strlcpy(out->error, "Failed creating PDF extractor pipe", sizeof(out->error));
        return false;
    }

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        /* Silence stderr to avoid polluting daemon logs on quirky PDFs. */
        FILE *dn = fopen("/dev/null", "w");
        if (dn) {
            dup2(fileno(dn), STDERR_FILENO);
            fclose(dn);
        }
        execlp("pdftotext", "pdftotext", "-enc", "UTF-8", tmp_in, "-", (char *)NULL);
        _exit(127);
    }

    close(pipefd[1]);
    RosieStr raw;
    rosie_str_init(&raw, 4096u);
    char buf[4096];
    for (;;) {
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n <= 0) break;
        if (raw.len + (size_t)n <= ROSIE_DOC_MAX_OUT_BYTES) {
            (void)rosie_str_append_len(&raw, buf, (size_t)n);
        }
    }
    close(pipefd[0]);

    int status = 0;
    if (pid > 0) (void)waitpid(pid, &status, 0);
    unlink(tmp_in);

    int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (exit_code == 127) {
        /* `pdftotext` not installed on this host -> degrade cleanly without losing the PDF! */
        rosie_str_clear(&raw);
        out->metadata_only = true;
        return true;
    }
    if (exit_code != 0) {
        rosie_str_clear(&raw);
        rosie_strlcpy(out->error, "PDF extraction failed (encrypted or corrupted PDF)", sizeof(out->error));
        return false;
    }

    /* Split on ASCII form-feed `\f` into deterministic Page 1..N TOC sections. */
    RosieStr md;
    rosie_str_init(&md, raw.len + 256u);
    const char *p = raw.data ? raw.data : "";
    int page = 1;
    while (*p) {
        const char *ff = strchr(p, '\f');
        size_t plen = ff ? (size_t)(ff - p) : strlen(p);
        char *page_txt = rosie_strndup(p, plen);
        if (page_txt) {
            rosie_str_trim_inplace(page_txt);
            if (page_txt[0]) {
                char ptitle[48];
                snprintf(ptitle, sizeof(ptitle), "Page %d", page);
                (void)doc_push_section(out, ptitle, 1, -1, page, page, page_txt);
                (void)rosie_str_append_fmt(&md, "## %s\n\n%s\n\n", ptitle, page_txt);
            }
            free(page_txt);
        }
        page++;
        if (!ff) break;
        p = ff + 1;
    }
    rosie_str_clear(&raw);
    out->full_markdown = rosie_str_take(&md);
    if (out->n_sections == 0u) {
        /* Scanned image-only PDF with zero text layer -> store safely as metadata_only. */
        out->metadata_only = true;
    }
    return true;
#endif
}

/* ---------- 5. Public Dispatcher ---------- */

bool rosie_doc_extract(const RosieDocExtractorRegistry *reg,
                       const char *filename,
                       const char *mime_opt,
                       const uint8_t *bytes,
                       size_t len,
                       RosieExtractedDoc *out) {
    if (!out) return false;
    rosie_extracted_doc_init(out);

    const char *fname = filename ? filename : "";
    const char *mime  = (mime_opt && *mime_opt) ? mime_opt : rosie_doc_guess_mime(fname);

    /* 1. Custom registered plugins take highest priority (Open/Closed Principle). */
    if (reg) {
        for (size_t i = 0u; i < reg->n_plugins; i++) {
            const RosieDocExtractorPlugin *pl = &reg->plugins[i];
            if (pl->can_handle(fname, mime)) {
                return pl->extract(pl->ctx, fname, mime, bytes, len, out);
            }
        }
    }

    if (!bytes || len == 0u) {
        out->full_markdown = rosie_strdup("");
        return true;
    }

    /* 2. Markdown via vendored MIT `md4c` */
    if (rosie_str_ieq(mime, "text/markdown") || has_ext_ci(fname, ".md") || has_ext_ci(fname, ".markdown")) {
        return extract_markdown_md4c(bytes, len, out);
    }

    /* 3. OOXML / ODF via vendored MIT `miniz` + `yxml` */
    if (has_ext_ci(fname, ".docx") || has_ext_ci(fname, ".xlsx") ||
        has_ext_ci(fname, ".pptx") || has_ext_ci(fname, ".odt")) {
        return extract_ooxml_zip(fname, bytes, len, out);
    }

    /* 4. PDF via out-of-process CLI adapter (never crashes host daemon!) */
    if (rosie_str_ieq(mime, "application/pdf") || has_ext_ci(fname, ".pdf")) {
        if (!reg || reg->enable_pdf_cli) {
            return extract_pdf_cli(bytes, len, out);
        }
        out->metadata_only = true;
        return true;
    }

    /* 5. Images via Rosie's existing PP-OCRv4 / VLM callback */
    if (rosie_str_starts_with_ci(mime, "image/")) {
        if (reg && reg->image_ocr_fn) {
            char *ocr = NULL;
            if (reg->image_ocr_fn(reg->image_ocr_ctx, bytes, len, mime, &ocr) && ocr && ocr[0]) {
                out->full_markdown = ocr;
                (void)doc_push_section(out, "Image OCR", 1, -1, 0, 0, ocr);
                return true;
            }
            free(ocr);
        }
        out->metadata_only = true;
        return true;
    }

    /* 6. Plain text / code / structured config */
    if (rosie_str_starts_with_ci(mime, "text/") ||
        rosie_str_ieq(mime, "application/json") ||
        rosie_str_ieq(mime, "application/toml") ||
        rosie_str_ieq(mime, "application/yaml")) {
        return extract_plain_text(fname, bytes, len, out);
    }

    /* 7. Any other binary format: never fail or drop — preserve safely as metadata_only! */
    out->metadata_only = true;
    out->full_markdown = rosie_strdup("");
    return true;
}
