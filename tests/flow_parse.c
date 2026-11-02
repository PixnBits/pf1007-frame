#include "flow_parse.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Longest-first is applied at match time. These are the legend ids. */
static const char *const k_tok[] = {
    "02-looking", "02-scanning",
    "30p2", "37p2", "37r", "37c", "38e", "38h", "38u",
    "06kp", "06av", "06aw", "06tm", "06z",
    "05b", "05e", "05m", "05s", "05y",
    "07y", "07z", "07c", "07h", "07l",
    "08n", "08a",
    "20t", "20c", "20p", "20s", "20w", "20x", "20e", "20l", "20d",
    "02o", "02e", "04s", "04e", "04x",
    "06k", "06a", "06c", "06s", "06x", "06e", "06r", "06f", "06w", "06t",
    "B0", "B1", "B2",
    "01", "02", "03n", "03", "04", "05", "07", "08", "09",
    "10", "11", "12", "20",
    "30", "31", "32", "33", "34", "35", "36", "37", "38",
    "OPEN", "NAME", "MSG",
    NULL
};

static const char *const k_v69[] = {
    "30p2", "37", "37p2", "37r", "37c", "38", "38e", "38h", "38u", NULL
};

static int is_v69_tok(const char *tok) {
    int i;
    for (i = 0; k_v69[i]; i++) if (strcmp(k_v69[i], tok) == 0) return 1;
    return 0;
}

static void trim(char *s) {
    char *e;
    char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) {
        e--;
        *e = 0;
    }
}

static int contains_tbd(const char *s) {
    return s && strstr(s, "TBD-spec") != NULL;
}

/* "10 seconds" and "30 s" are durations. Screen 10 is the hold panel. */
static int followed_by_duration(const char *s) {
    while (*s == ' ') s++;
    if (strncmp(s, "seconds", 7) == 0 || strncmp(s, "second", 6) == 0) return 1;
    if (strncmp(s, "minutes", 7) == 0 || strncmp(s, "minute", 6) == 0) return 1;
    if (strncmp(s, "hours", 5) == 0 || strncmp(s, "hour", 4) == 0) return 1;
    /* "12-hour" / "24-hour" / "12hr" is a format name, not screen 12. */
    if (strncmp(s, "-hour", 5) == 0) return 1;
    if (strncmp(s, "hr", 2) == 0 && !isalnum((unsigned char)s[2])) return 1;
    if (strncmp(s, "min", 3) == 0 && !isalnum((unsigned char)s[3])) return 1;
    if (strncmp(s, "ms", 2) == 0 && !isalnum((unsigned char)s[2])) return 1;
    if (*s == 's' && !isalnum((unsigned char)s[1])) return 1;
    if (*s == '%') return 1;
    return 0;
}

static int boundary_ok(const char *s, int i, int n) {
    unsigned char prev, next;
    int k;
    int digits;
    if (i > 0) {
        prev = (unsigned char)s[i - 1];
        if (isalnum(prev)) return 0;
    }
    next = (unsigned char)s[i + n];
    if (isalnum(next)) return 0;
    /* 10:00 is a clock. 06av: and 36: are screen labels. */
    if (next == ':') {
        unsigned char after = (unsigned char)s[i + n + 1];
        if (isdigit(after)) return 0;
    }
    digits = n > 0;
    for (k = 0; k < n; k++) {
        if (!isdigit((unsigned char)s[i + k])) digits = 0;
    }
    if (digits && followed_by_duration(s + i + n)) return 0;
    return 1;
}

/* "B0/B1" and "06a/06c" are alternatives. A URL slash is not. */
static int slash_token_pair(const char *text) {
    int t, u;
    if (!text || !strchr(text, '/')) return 0;
    for (t = 0; k_tok[t]; t++) {
        for (u = 0; k_tok[u]; u++) {
            char buf[40];
            if (t == u) continue;
            snprintf(buf, sizeof buf, "%s/%s", k_tok[t], k_tok[u]);
            if (strstr(text, buf)) return 1;
        }
    }
    return 0;
}

/* The result drops a button note ("; `retry` → 06c"). A semicolon that
   continues the sentence ("; band hides after 8 s → 20p") stays. */
void flow_primary(const char *in, char *out, size_t cap) {
    size_t n = 0;
    int inq = 0;
    if (!out || cap == 0) return;
    if (!in) {
        out[0] = 0;
        return;
    }
    for (; *in && n + 1 < cap; in++) {
        if (*in == '"') inq = !inq;
        if (!inq && *in == ';') {
            const char *r = in + 1;
            while (*r == ' ' || *r == '\t') r++;
            /* "Back or `other-net` → 36" is the next visit, not this landing. */
            if (strncmp(r, "Back", 4) == 0 && r[4] && !isalnum((unsigned char)r[4])) break;
            if (*r == '`') break;
            /* "20l if not ready" is the slow path. The screen column is the landing. */
            if (strstr(r, "if not")) break;
            /* "setup later reaches 05e" is a later visit. A tail that
               arrows ("band hides after 8 s → 20p") or says "then 01"
               is this step. */
            if (!strstr(r, "→") && !strstr(r, "then")) break;
        }
        out[n++] = *in;
    }
    out[n] = 0;
}

/* Collect screen tokens. mode_any is 1 when the text says or / /. */
static int collect_tokens(const char *text, char out[][16], int cap, int *mode_any) {
    int n = 0;
    int i;
    int any = 0;
    if (mode_any) *mode_any = 0;
    if (!text) return 0;
    /* " or ", "(or ", and " / " list alternatives. A bare slash in a URL does not.
       "06a/06c" has no spaces and is still two screens. */
    any = (strstr(text, " or ") != NULL) || (strstr(text, "(or ") != NULL) ||
          (strstr(text, " / ") != NULL) || slash_token_pair(text);
    if (mode_any) *mode_any = any;
    for (i = 0; text[i];) {
        int best = -1;
        int blen = 0;
        int t;
        for (t = 0; k_tok[t]; t++) {
            int len = (int)strlen(k_tok[t]);
            if (len > blen && strncmp(text + i, k_tok[t], (size_t)len) == 0 &&
                boundary_ok(text, i, len)) {
                best = t;
                blen = len;
            }
        }
        if (best >= 0) {
            if (n < cap) {
                snprintf(out[n], 16, "%s", k_tok[best]);
                n++;
            }
            i += blen;
        } else {
            i++;
        }
    }
    return n;
}

static const char *canon_tok(const char *tok) {
    if (strcmp(tok, "02-looking") == 0) return "02-wifi-list-looking";
    if (strcmp(tok, "02-scanning") == 0) return "02-wifi-list-scanning";
    return tok;
}

/* "action Next → 03" names the button, not the screen this step lands on. */
static int action_before_arrow(const char *s) {
    const char *a;
    int depth = 0;
    const char *p;
    if (!s) return 0;
    a = strstr(s, "action ");
    if (!a) return 0;
    for (p = s; *p && p < a; p++) {
        if (*p == '(') depth++;
        else if (*p == ')' && depth > 0) depth--;
    }
    if (depth != 0) return 0;
    for (p = a; *p; p++) {
        if (*p == '(') depth++;
        else if (*p == ')' && depth > 0) depth--;
        else if (depth == 0 && strncmp(p, "→", 3) == 0) return 1;
    }
    return 0;
}

/* "`retry` → 04" is the button's next screen, not the landing. */
static int backtick_before_arrow(const char *s) {
    const char *arrow = NULL;
    const char *tick;
    int depth = 0;
    const char *p;
    if (!s) return 0;
    for (p = s; *p; p++) {
        if (*p == '(') depth++;
        else if (*p == ')' && depth > 0) depth--;
        else if (depth == 0 && strncmp(p, "→", 3) == 0) {
            arrow = p;
            break;
        }
    }
    if (!arrow) return 0;
    tick = strchr(s, '`');
    return tick && tick < arrow;
}

/* 1 when a "→" sits outside parentheses. */
static int arrow_outside_parens(const char *s) {
    int depth = 0;
    const char *p;
    if (!s) return 0;
    for (p = s; *p; p++) {
        if (*p == '(') depth++;
        else if (*p == ')' && depth > 0) depth--;
        else if (depth == 0 && strncmp(p, "→", 3) == 0) return 1;
    }
    return 0;
}

static int token_matches_screen(const char *tok, const char *screen) {
    const char *canon;
    size_t n;
    if (!tok || !screen || !screen[0]) return 0;
    canon = canon_tok(tok);
    n = strlen(canon);
    if (strncmp(screen, canon, n) != 0) return 0;
    /* Legend aliases are one screen. Short ids still match id or id-... */
    if (canon != tok) return screen[n] == 0;
    return screen[n] == 0 || screen[n] == '-';
}

/* Index of the first token after an outside arrow. "04 → success" has
   none, so the token before the arrow (index 0) is the landing. */
static int index_after_arrow(const char *s, char tok[][16], int n) {
    const char *p;
    int depth = 0;
    int i;
    int saw = 0;
    if (!s || n < 1) return 0;
    for (p = s; *p; p++) {
        if (*p == '(') depth++;
        else if (*p == ')' && depth > 0) depth--;
        else if (depth == 0 && strncmp(p, "→", 3) == 0) {
            p += 3;
            saw = 1;
            break;
        }
    }
    if (!saw) return n - 1;
    for (; *p; p++) {
        int at = (int)(p - s);
        for (i = 0; i < n; i++) {
            int len = (int)strlen(tok[i]);
            if (strncmp(p, tok[i], (size_t)len) == 0 && boundary_ok(s, at, len))
                return i;
        }
    }
    return 0;
}

int flow_screen_ok(const char *expected, const char *actual, const char *also,
                   const char *stay_col) {
    char tok[8][16];
    char clause[1280];
    int any = 0;
    int n;
    int i;
    const char *use;
    /* Button notes after ';' are not the screen this step lands on. */
    flow_primary(expected, clause, sizeof clause);
    use = clause;
    n = collect_tokens(use, tok, 8, &any);
    if (n == 0) {
        /* Removing a source that keeps photos lands on the sources list.
           The stay column is the confirm dialog this step started on. */
        if (use && strstr(use, "Kept photos"))
            return token_matches_screen("05", actual);
        use = stay_col ? stay_col : "";
        n = collect_tokens(use, tok, 8, &any);
        any = 0;
        if (n == 0) return 1;
        /* Stay on the last token of the screen column. */
        return token_matches_screen(tok[n - 1], actual) ||
               token_matches_screen(tok[n - 1], also);
    }
    if (any) {
        for (i = 0; i < n; i++) {
            if (token_matches_screen(tok[i], actual) || token_matches_screen(tok[i], also))
                return 1;
        }
        return 0;
    }
    /* "action Next → 03" is a button note: the first token is the landing.
       Otherwise the first token after an outside arrow is the landing
       ("→ 30p2; 37 then shows…" must not settle on 37). "then" with no
       arrow still uses the last token. An arrow inside parentheses is a
       note (Back → 05s). */
    if (use && (action_before_arrow(use) || backtick_before_arrow(use)))
        i = 0;
    else if (use && arrow_outside_parens(use))
        i = index_after_arrow(use, tok, n);
    else if (use && strstr(use, "then") != NULL)
        i = n - 1;
    else
        i = 0;
    return token_matches_screen(tok[i], actual) || token_matches_screen(tok[i], also);
}

static int cell_v69(const char *s) {
    char tok[8][16];
    int n, i, any = 0;
    if (!s) return 0;
    if (strstr(s, "[v6.9]")) return 1;
    n = collect_tokens(s, tok, 8, &any);
    for (i = 0; i < n; i++) if (is_v69_tok(tok[i])) return 1;
    return 0;
}

static void split_row(char *line, char cells[][1280], int *nc) {
    char *p = line;
    int n = 0;
    if (*p == '|') p++;
    while (n < 6) {
        char *bar = strchr(p, '|');
        size_t len;
        if (!bar) bar = p + strlen(p);
        len = (size_t)(bar - p);
        if (len >= 1280) len = 1279;
        memcpy(cells[n], p, len);
        cells[n][len] = 0;
        trim(cells[n]);
        n++;
        if (*bar == 0) break;
        p = bar + 1;
    }
    *nc = n;
}

static void note_alt(flow_step_t *s, const char *cell) {
    const char *p;
    if (!cell) return;
    /* "(variant)" and "(variant, Settings mode)" are side branches. */
    if (strstr(cell, "(variant)") || strstr(cell, "(variant,")) s->variant = 1;
    p = strstr(cell, "(alt");
    if (!p) return;
    p = strstr(p, "from");
    if (!p) {
        s->alt_from = 1;
        return;
    }
    p += 4;
    while (*p == ' ') p++;
    s->alt_from = atoi(p);
    if (s->alt_from < 1) s->alt_from = 1;
}

int flow_parse(const char *path, flow_t *out, int cap) {
    FILE *f;
    char line[2048];
    int n = 0;
    int in_end = 0;
    int end_body = 0;
    if (!path || !out || cap < 1) return -1;
    f = fopen(path, "r");
    if (!f) return -1;
    memset(out, 0, sizeof(*out) * (size_t)cap);
    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        flow_t *cur;
        if (nl) *nl = 0;
        if (strncmp(line, "## F", 4) == 0 && isdigit((unsigned char)line[4])) {
            int num = 0;
            if (n >= cap) {
                fclose(f);
                return -1;
            }
            sscanf(line + 3, "F%d", &num);
            cur = &out[n++];
            snprintf(cur->id, sizeof cur->id, "F%02d", num);
            snprintf(cur->title, sizeof cur->title, "%s", line + 3);
            trim(cur->title);
            cur->title_v69 = strstr(line, "[v6.9]") != NULL;
            in_end = 0;
            end_body = 0;
            continue;
        }
        if (n == 0) continue;
        cur = &out[n - 1];
        if (strncmp(line, "end_state:", 10) == 0) {
            in_end = 1;
            end_body = 0;
            continue;
        }
        if (in_end) {
            trim(line);
            if (strcmp(line, "```") == 0) {
                if (!end_body) {
                    end_body = 1;
                    continue;
                }
                in_end = 0;
                continue;
            }
            if (!end_body || line[0] == 0) continue;
            if (cur->nend < FLOW_ENDS) {
                snprintf(cur->end_line[cur->nend], sizeof cur->end_line[0], "%s", line);
                cur->end_tbd[cur->nend] = contains_tbd(line);
                cur->nend++;
            }
            continue;
        }
        if (line[0] != '|') continue;
        {
            char cells[6][1280];
            int nc = 0;
            flow_step_t *s;
            int i;
            memset(cells, 0, sizeof cells);
            split_row(line, cells, &nc);
            if (nc < 4) continue;
            if (cells[0][0] == '-' || strcmp(cells[0], "step") == 0) continue;
            if (!isdigit((unsigned char)cells[0][0]) && !strstr(cells[0], "alt") &&
                !strstr(cells[1], "alt") && !strstr(cells[1], "variant"))
                continue;
            if (cur->nsteps >= FLOW_STEPS) continue;
            s = &cur->steps[cur->nsteps++];
            s->step_no = atoi(cells[0]);
            snprintf(s->screen, sizeof s->screen, "%s", cells[1]);
            snprintf(s->input, sizeof s->input, "%s", cells[2]);
            snprintf(s->expected, sizeof s->expected, "%s", cells[3]);
            note_alt(s, cells[1]);
            note_alt(s, cells[0]);
            note_alt(s, cells[2]);
            s->screen_tbd = contains_tbd(s->screen);
            s->input_tbd = contains_tbd(s->input);
            s->expected_tbd = contains_tbd(s->expected);
            s->v69 = cell_v69(s->screen) || cell_v69(s->input) || cell_v69(s->expected);
        }
    }
    fclose(f);
    return n;
}

int flow_has_tbd(const flow_t *f) {
    int i;
    if (!f) return 0;
    for (i = 0; i < f->nsteps; i++) {
        if (f->steps[i].screen_tbd || f->steps[i].input_tbd || f->steps[i].expected_tbd)
            return 1;
    }
    for (i = 0; i < f->nend; i++) if (f->end_tbd[i]) return 1;
    return 0;
}

int flow_has_v69(const flow_t *f) {
    int i;
    if (!f) return 0;
    if (f->title_v69) return 1;
    for (i = 0; i < f->nsteps; i++) if (f->steps[i].v69) return 1;
    return 0;
}

static void known_err(char *err, size_t err_n, const char *msg) {
    if (!err || err_n == 0) return;
    snprintf(err, err_n, "%s", msg ? msg : "");
}

static int known_known_id(const char *id, const flow_t *flows, int nflows) {
    int i;
    if (!flows) return 0;
    for (i = 0; i < nflows; i++) if (strcmp(flows[i].id, id) == 0) return 1;
    return 0;
}

/* 0 skip, 1 entry, -1 malformed. */
static int known_take(char *line, char *id, size_t id_n) {
    char *p;
    char *reason;
    trim(line);
    if (line[0] == 0 || line[0] == '#') return 0;
    if (line[0] != 'F' || !isdigit((unsigned char)line[1]) ||
        !isdigit((unsigned char)line[2]))
        return -1;
    if (line[3] != ' ' && line[3] != '\t') return -1;
    if (id_n < 4) return -1;
    id[0] = 'F';
    id[1] = line[1];
    id[2] = line[2];
    id[3] = 0;
    p = line + 3;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) return -1;
    reason = p;
    while (*reason) {
        if (*reason == '\t') return -1;
        reason++;
    }
    return 1;
}

int flow_known_load(const char *path, char ids[][8], int cap, char *err, size_t err_n,
                    const flow_t *flows, int nflows) {
    FILE *f;
    char line[512];
    char seen[64][8];
    int n = 0;
    int lineno = 0;
    if (err && err_n) err[0] = 0;
    if (!path || cap < 0) {
        known_err(err, err_n, "bad arguments");
        return -1;
    }
    f = fopen(path, "r");
    if (!f) {
        known_err(err, err_n, "known-failing.txt missing");
        return -1;
    }
    while (fgets(line, sizeof line, f)) {
        char id[8];
        int take;
        int i;
        lineno++;
        if (strchr(line, '\n') == NULL && !feof(f)) {
            known_err(err, err_n, "known-failing line too long");
            fclose(f);
            return -1;
        }
        {
            char *nl = strchr(line, '\n');
            if (nl) *nl = 0;
        }
        take = known_take(line, id, sizeof id);
        if (take == 0) continue;
        if (take < 0) {
            snprintf(err, err_n, "malformed known-failing line %d", lineno);
            fclose(f);
            return -1;
        }
        if (!known_known_id(id, flows, nflows)) {
            snprintf(err, err_n, "unknown flow %s", id);
            fclose(f);
            return -1;
        }
        for (i = 0; i < n; i++) {
            if (strcmp(seen[i], id) == 0) {
                snprintf(err, err_n, "duplicate %s", id);
                fclose(f);
                return -1;
            }
        }
        if (n >= cap || n >= 64) {
            known_err(err, err_n, "too many known-failing entries");
            fclose(f);
            return -1;
        }
        snprintf(seen[n], 8, "%s", id);
        if (ids) snprintf(ids[n], 8, "%s", id);
        n++;
    }
    fclose(f);
    return n;
}
