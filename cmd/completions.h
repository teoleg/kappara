/*
 * cmd/completions.h -- the big model for programs on other machines
 *
 * Benchmarks and other AI programs talk to a model over HTTP in the format that
 * OpenAI made common.  This has the part that they need to score a model:
 *
 *   POST /v1/completions   prompt        a text, a list of tokens, or a list of either
 *                          max_tokens    write so many (16)
 *                          stop          a text or a list of them: end before it
 *                          logprobs      1: also how likely each token was
 *                          echo          true: also for the tokens of the prompt
 *   GET  /v1/models        the name of the model
 *
 * It always takes the most likely token: temperature, seed and what else is in a
 * request are ignored.  The connection is closed after each answer.
 *
 * A test asks the same question once for each possible answer.  So what was read stays,
 * with the scores, and the next prompt is only read from where it is different.
 *
 * cmd/modeld.c has this in kappara, tools/serve-model.c on the machine that builds it.
 * They give net_get() and net_put().
 */
#ifndef CMD_COMPLETIONS_H
#define CMD_COMPLETIONS_H

#include "bigmodel.h"

#define ROOM		1024		/* tokens of a prompt and what follows it */
#define REQUEST_MAX	65536		/* bytes */
#define MODEL_NAME	"smollm2-1.7b-instruct-4bit"

static int net_get(char *buf, int size);	/* bytes, or 0 at the end */
static int net_put(const char *s, int len);	/* 0, or -1 when the other side is gone */

/* ---- Reading JSON -------------------------------------------------- */

static const char *js_space(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return p;
}

/* The end of the value at p, or 0 when it is not JSON. */
static const char *js_skip(const char *p, int depth)
{
	p = js_space(p);
	if (*p == '"') {
		for (p++; *p != '"'; p++) {
			if (*p == '\\') p++;
			if (!*p) return 0;
		}
		return p + 1;
	}
	if (*p == '[' || *p == '{') {
		char end = *p == '[' ? ']' : '}';
		if (depth > 8) return 0;
		p = js_space(p + 1);
		while (*p != end) {
			p = js_skip(p, depth + 1);
			if (!p) return 0;
			p = js_space(p);
			if (*p == ',' || *p == ':') p = js_space(p + 1);
			else if (*p != end) return 0;
		}
		return p + 1;
	}
	const char *start = p;
	while (*p && !strchr(",:]} \t\r\n", *p)) p++;
	return p > start ? p : 0;
}

/* The value of a field of the object at p, or 0. */
static const char *js_field(const char *p, const char *name)
{
	size_t len = strlen(name);
	p = js_space(p);
	if (*p != '{') return 0;
	for (p = js_space(p + 1); *p == '"'; ) {
		const char *key = p + 1, *end = js_skip(p, 0);
		if (!end) return 0;
		p = js_space(end);
		if (*p != ':') return 0;
		p = js_space(p + 1);
		if ((size_t)(end - 1 - key) == len && !memcmp(key, name, len)) return p;
		p = js_skip(p, 0);
		if (!p) return 0;
		p = js_space(p);
		if (*p == ',') p = js_space(p + 1);
	}
	return 0;
}

/* The elements of a list, one after the other: 0 at the end. */
static const char *js_first(const char *list)
{
	const char *p = js_space(list);
	if (*p != '[') return 0;
	p = js_space(p + 1);
	return *p == ']' ? 0 : p;
}

static const char *js_next(const char *p)
{
	p = js_skip(p, 0);
	if (!p) return 0;
	p = js_space(p);
	return *p == ',' ? js_space(p + 1) : 0;
}

static int js_hex(const char *p)	/* 4 digits, or -1 */
{
	int v = 0;
	for (int i = 0; i < 4; i++) {
		int c = p[i] | 32;
		if (c >= '0' && c <= '9') v = v * 16 + c - '0';
		else if (c >= 'a' && c <= 'f') v = v * 16 + c - 'a' + 10;
		else return -1;
	}
	return v;
}

/* The text of the string at p as UTF-8.  Returns its length, or -1. */
static int js_text(const char *p, char *out, int size)
{
	int n = 0;
	p = js_space(p);
	if (*p++ != '"') return -1;
	while (*p != '"') {
		if (!*p || n + 5 > size) return -1;
		if (*p != '\\') {
			out[n++] = *p++;
			continue;
		}
		static const char from[] = "nrtbf\"\\/", to[] = "\n\r\t\b\f\"\\/";
		const char *e = p[1] ? strchr(from, p[1]) : 0;
		if (e) {
			out[n++] = to[e - from];
			p += 2;
			continue;
		}
		int c = p[1] == 'u' ? js_hex(p + 2) : -1;
		if (c <= 0) return -1;
		p += 6;
		if (c >= 0xD800 && c < 0xDC00 && p[0] == '\\' && p[1] == 'u') {
			int low = js_hex(p + 2);
			if (low < 0xDC00 || low > 0xDFFF) return -1;
			c = 0x10000 + ((c - 0xD800) << 10) + low - 0xDC00;
			p += 6;
		}
		if (c < 0x80) out[n++] = (char)c;
		else {
			if (c < 0x800) out[n++] = (char)(0xC0 | c >> 6);
			else {
				if (c < 0x10000) out[n++] = (char)(0xE0 | c >> 12);
				else {
					out[n++] = (char)(0xF0 | c >> 18);
					out[n++] = (char)(0x80 | (c >> 12 & 63));
				}
				out[n++] = (char)(0x80 | (c >> 6 & 63));
			}
			out[n++] = (char)(0x80 | (c & 63));
		}
	}
	out[n] = 0;
	return n;
}

/* ---- Writing the answer -------------------------------------------- */

static char reply[1024];
static int  reply_len, net_gone;

static void flush_reply(void)
{
	if (reply_len && !net_gone && net_put(reply, reply_len) < 0) net_gone = 1;
	reply_len = 0;
}

static void put_byte(int c)
{
	if (reply_len == (int)sizeof(reply)) flush_reply();
	reply[reply_len++] = (char)c;
}

static void put_plain(const char *s) { while (*s) put_byte(*s++); }

static void put_number(long n)
{
	char t[24];
	snprintf(t, sizeof(t), "%ld", n);
	put_plain(t);
}

/* A logarithm of a probability: 0 or less. */
static void put_score(float f)
{
	char t[32];
	long millionths = (long)(-(double)f * 1e6 + 0.5);
	if (millionths < 0) millionths = 0;
	snprintf(t, sizeof(t), "-%ld.%06ld", millionths / 1000000, millionths % 1000000);
	put_plain(t);
}

/* Text inside a JSON string.  A token can be a part of a character: that is
 * not UTF-8, and is shown as U+FFFD. */
static void put_text(const char *s, int len)
{
	static const char hex[] = "0123456789abcdef";
	for (int i = 0; i < len; ) {
		unsigned char c = (unsigned char)s[i];
		int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2
		         : c >= 0xF0 && c < 0xF5 ? 3 : -1;
		for (int k = 1; k <= more; k++)
			if (i + k >= len || (s[i + k] & 0xC0) != 0x80) more = -1;
		if (more < 0) {
			put_plain("\\ufffd");
			i++;
			continue;
		}
		if (c == '"' || c == '\\') {
			put_byte('\\');
			put_byte(c);
		} else if (c < 32) {
			put_plain("\\u00");
			put_byte(hex[c >> 4]);
			put_byte(hex[c & 15]);
		} else {
			for (int k = 0; k <= more; k++) put_byte(s[i + k]);
		}
		i += more + 1;
	}
}

static void put_token(int t)
{
	put_byte('"');
	put_text(big_text + big_text_at[t], (int)(big_text_at[t + 1] - big_text_at[t]));
	put_byte('"');
}

static void put_head(const char *status)
{
	reply_len = 0;
	put_plain("HTTP/1.1 ");
	put_plain(status);
	put_plain("\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n");
}

static void put_error(const char *status, const char *what)
{
	put_head(status);
	put_plain("{\"error\":{\"message\":\"");
	put_plain(what);
	put_plain("\"}}\n");
}

/* ---- Scores -------------------------------------------------------- */

/* The natural logarithm of a > 0: a = m * 2^e with m near 1, and a series for m. */
static double log1(double a)
{
	int e = 0;
	while (a > 1.4142135623730951) { a *= 0.5; e++; }
	while (a < 0.7071067811865476) { a *= 2; e--; }
	double s = (a - 1) / (a + 1), z = s * s;
	return e * 0.6931471805599453 + 2 * s * (1 + z * (1.0/3 + z * (1.0/5
	       + z * (1.0/7 + z * (1.0/9 + z * (1.0/11))))));
}

static int   seen[ROOM + 1], n_seen;	/* the tokens in the cache */
static float seen_score[ROOM + 1];	/* how likely each was after those before it */
static int   best[ROOM];		/* the most likely token after each */
static float best_score[ROOM];
static int   n_read;			/* since the request came */

/* Read tokens until the first n are in the cache, with their scores. */
static void read_to(const int *token, int n)
{
	int at = 0;
	while (at < n_seen && at < n && seen[at] == token[at]) at++;
	if (at == n) return;
	if (at) at--;		/* what comes after that one is needed again */
	n_seen = at;
	while (at < n && !net_gone) {
		int k = n - at >= BIG_BATCH ? BIG_BATCH : 1;
		big_read(token + at, k, at);
		for (int t = 0; t < k; t++) {
			int   b = big_after(t);
			float top = big_logits[b];
			v4    all = v4_all(0);
			for (int i = 0; i < (int)big->vocab; i += 4)
				all += v4_exp(V(big_logits + i) - top);
			float rest = (float)log1((double)v4_sum(all));
			best[at + t]       = b;
			best_score[at + t] = -rest;
			if (at + t + 1 < n)
				seen_score[at + t + 1] = big_logits[token[at + t + 1]] - top - rest;
		}
		memcpy(seen + at, token + at, (size_t)k * sizeof(*seen));
		n_seen = at += k;
		n_read += k;
	}
}

/* ---- A request ----------------------------------------------------- */

static char request[REQUEST_MAX + 1], prompt_text[REQUEST_MAX + 1];
static int  prompt[REQUEST_MAX + 1];

/* The prompt at p as tokens.  Returns how many, or -1. */
static int read_prompt(const char *p)
{
	int n = 0;
	if (*p == '"') {
		if (js_text(p, prompt_text, sizeof(prompt_text)) < 0) return -1;
		return big_encode(prompt_text, prompt, 0, REQUEST_MAX);
	}
	for (p = js_first(p); p; p = js_next(p)) {
		long t = *p >= '0' && *p <= '9' ? atol(p) : -1;
		if (t < 0 || t >= (long)big->vocab) return -1;
		prompt[n++] = (int)t;
	}
	return n;
}

/* Where does the first of the stop texts start in s, or -1. */
static int find_stop(const char *s, const char *stop)
{
	static char text[256];
	int at = -1;
	const char *p = stop && *stop == '"' ? stop : stop ? js_first(stop) : 0;
	while (p) {
		if (js_text(p, text, sizeof(text)) > 0) {
			const char *f = strstr(s, text);
			if (f && (at < 0 || f - s < at)) at = (int)(f - s);
		}
		p = *stop == '"' ? 0 : js_next(p);
	}
	return at;
}

/* Answer one prompt of n tokens. */
static void complete(int index, int n, int most, const char *stop, int scores, int echo)
{
	static char wrote[ROOM * 16];
	int len = 0, total = n, cut = -1;
	if (most > ROOM - n + 1) most = ROOM - n + 1;
	read_to(prompt, n);
	while (total - n < most && !net_gone) {
		int t = best[total - 1];
		int bytes = (int)(big_text_at[t + 1] - big_text_at[t]);
		/* A benchmark that wants scores counts on the tokens it asked for. */
		if (!scores && (t == TOK_END || t == 0)) { cut = len; break; }
		if (len + bytes >= (int)sizeof(wrote)) break;
		prompt[total++] = t;
		memcpy(wrote + len, big_text + big_text_at[t], (size_t)bytes);
		wrote[len += bytes] = 0;
		cut = find_stop(wrote, stop);
		if (cut >= 0 || total - n == most) break;
		read_to(prompt, total);
	}
	if (index) put_byte(',');
	put_plain("{\"index\":");
	put_number(index);
	put_plain(",\"text\":\"");
	if (echo)
		for (int i = 0; i < n; i++)
			put_text(big_text + big_text_at[prompt[i]],
			         (int)(big_text_at[prompt[i] + 1] - big_text_at[prompt[i]]));
	put_text(wrote, cut >= 0 ? cut : len);
	put_plain("\",\"logprobs\":");
	if (!scores) {
		put_plain("null");
	} else {
		int from = echo ? 0 : n;
		put_plain("{\"tokens\":[");
		for (int i = from; i < total; i++) {
			if (i > from) put_byte(',');
			put_token(prompt[i]);
		}
		put_plain("],\"token_logprobs\":[");
		for (int i = from; i < total; i++) {
			if (i > from) put_byte(',');
			if (!i) put_plain("null");
			else put_score(i < n ? seen_score[i] : best_score[i - 1]);
		}
		put_plain("],\"top_logprobs\":[");
		for (int i = from; i < total; i++) {
			if (i > from) put_byte(',');
			if (!i) { put_plain("null"); continue; }
			put_byte('{');
			put_token(best[i - 1]);
			put_byte(':');
			put_score(best_score[i - 1]);
			put_byte('}');
		}
		put_plain("]}");
	}
	put_plain(cut >= 0 ? ",\"finish_reason\":\"stop\"}" : ",\"finish_reason\":\"length\"}");
}

static void completions(const char *body)
{
	const char *p = js_field(body, "prompt"), *most = js_field(body, "max_tokens");
	const char *scores = js_field(body, "logprobs"), *echo = js_field(body, "echo");
	int prompts = 0, tokens = 0;
	if (!p || (*p != '"' && *p != '[')) {
		put_error("400 Bad Request", "I need a prompt");
		return;
	}
	/* A list of tokens is one prompt, a list of anything else is several. */
	const char *first = *p == '[' ? js_first(p) : 0;
	int several = first && (*first == '"' || *first == '[');
	for (const char *q = several ? first : p; q; q = several ? js_next(q) : 0) {
		int n = read_prompt(q);
		if (n < 1 || n > ROOM) {
			put_error("400 Bad Request", n > ROOM
			          ? "the prompt has more than 1024 tokens"
			          : "I cannot read this prompt");
			return;
		}
		prompts++;
		tokens += n;
	}
	if (!prompts) {
		put_error("400 Bad Request", "the prompt is empty");
		return;
	}
	put_head("200 OK");
	put_plain("{\"object\":\"text_completion\",\"model\":\"" MODEL_NAME "\",\"choices\":[");
	flush_reply();
	int i = 0;
	for (const char *q = several ? first : p; q && !net_gone; q = several ? js_next(q) : 0) {
		int n = read_prompt(q), m = most && *most >= '0' && *most <= '9' ? atoi(most) : 16;
		complete(i++, n, m, js_field(body, "stop"),
		         scores && *scores >= '1' && *scores <= '9', echo && *echo == 't');
	}
	put_plain("],\"usage\":{\"prompt_tokens\":");
	put_number(tokens);
	put_plain("}}\n");
}

static int starts(const char *s, const char *with) { return !strncmp(s, with, strlen(with)); }

/* The value of Content-Length, or 0. */
static long body_length(const char *head)
{
	static const char name[] = "\ncontent-length:";
	for (; *head; head++) {
		int i = 0;
		while (name[i] && (head[i] >= 'A' && head[i] <= 'Z' ? head[i] | 32 : head[i]) == name[i]) i++;
		if (name[i]) continue;
		head += i;
		while (*head == ' ') head++;
		return atol(head);
	}
	return 0;
}

/* Read a request from the connection and answer it. */
static void serve(void)
{
	int len = 0, got;
	char *body = 0;
	long want = 0, start = big_ms();
	net_gone = n_read = reply_len = 0;
	while (!body || request + len < body + want) {
		if (len == REQUEST_MAX) {
			put_error("413 Payload Too Large", "the request is too long");
			flush_reply();
			return;
		}
		got = net_get(request + len, REQUEST_MAX - len);
		if (got <= 0) return;
		len += got;
		request[len] = 0;
		if (!body && (body = strstr(request, "\r\n\r\n"))) {
			*body = 0;
			body += 4;
			want = body_length(request);
			if (want < 0) want = 0;
			if (want > REQUEST_MAX - (body - request)) want = REQUEST_MAX;	/* 413 */
		}
	}
	body[want] = 0;
	if (starts(request, "POST /v1/completions ")) completions(body);
	else if (starts(request, "GET /v1/models ")) {
		put_head("200 OK");
		put_plain("{\"object\":\"list\",\"data\":[{\"id\":\"" MODEL_NAME "\",\"object\":\"model\"}]}\n");
	} else put_error("404 Not Found", "there is /v1/completions and /v1/models");
	flush_reply();
	if (n_read) printf("read %d tokens in %ld ms%s\n", n_read, big_ms() - start,
	                   net_gone ? ", and nobody waited for the answer" : "");
	fflush(stdout);
}

#endif /* CMD_COMPLETIONS_H */
