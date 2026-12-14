/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Can a browser get at the card without the PIN?
 *
 *     make check-hare
 *
 * check-xfer proves a path cannot climb out of a root. This proves the routes
 * that use it are actually behind the lock - which is a separate claim, and the
 * one that fails when somebody adds a convenient endpoint and forgets. Every
 * route is tried twice: once with no session at all, and once with a session,
 * so a route that is accidentally public shows up as a pass where a 401 was
 * wanted.
 *
 * Also here: the lockout, which is the entire reason a four-digit PIN is a lock
 * rather than a doorbell. Ten thousand guesses is seconds of scripting; five
 * tries and a wait is not.
 *
 * A real server on a real socket, against a real directory tree in /tmp.
 */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include "../src/hare.h"
#include "../src/xfer.h"

static int failures;

/* The art match route's handler, standing in for the launcher's: how much of
 * the body it was handed. */
static size_t g_art_seen;

static char *art_seen(const char *folder, const char *body, size_t *len,
                      char *why, size_t wn)
{
	char *out = malloc(3);

	(void)folder; (void)why; (void)wn;
	g_art_seen = strlen(body);
	if (out) { memcpy(out, "{}", 3); *len = 2; }
	return out;
}

#define CHECK(cond, ...)                                                      \
	do {                                                                      \
		if (!(cond)) {                                                        \
			printf("  FAIL: ");                                               \
			printf(__VA_ARGS__);                                              \
			printf("\n        at %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
			failures++;                                                       \
		}                                                                     \
	} while (0)

static char g_root[128], g_card[160], g_roms[160], g_web[160], g_shared[160];

/* What the update hook was handed, for the update checks. */
static char g_cookie[128];

/* ---- the server on its own thread ------------------------------------ */

static pthread_t    g_thread;
static volatile int g_stop;

static void *server_loop(void *u)
{
	(void)u;
	while (!g_stop) { hare_poll(); usleep(200); }
	return NULL;
}

static bool serve_up(void)
{
	g_stop = 0;
	if (!hare_start(g_roms, g_card, g_shared, g_web)) return false;
	pthread_create(&g_thread, NULL, server_loop, NULL);
	return true;
}

static void serve_down(void)
{
	if (g_thread) { g_stop = 1; pthread_join(g_thread, NULL); g_thread = 0; }
	hare_stop();
}

/* ---- an ordinary client ---------------------------------------------- */

static bool complete(const char *out, size_t got)
{
	const char *blank = strstr(out, "\r\n\r\n");
	const char *cl;
	long len;

	if (!blank) return false;
	cl = strstr(out, "Content-Length: ");
	if (!cl || cl > blank) return false;
	len = strtol(cl + 16, NULL, 10);
	return (size_t)(blank + 4 - out) + (size_t)len <= got;
}

/* One request, one answer. Returns the status, and copies the body out. */
static int req(const char *method, const char *path, const char *cookie,
               const void *body, size_t blen, char *outbody, size_t outn)
{
	struct sockaddr_in a;
	struct timeval tv = { 3, 0 };
	/* Room for the biggest listing the device sends (JSON_MAX, 2 MB), and
	 * static, as that is no size for a stack. The server is on its own
	 * thread, but only this one ever reads it. */
	static char resp[4 * 1024 * 1024];
	char head[1024];
	size_t got = 0, sent = 0;
	int fd, n, status = 0;

	fd = socket(AF_INET, SOCK_STREAM, 0);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = htons((unsigned short)hare_port());
	if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
		printf("  FAIL: connect: %s\n", strerror(errno));
		failures++;
		close(fd);
		return -1;
	}
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

	n = snprintf(head, sizeof head,
	             "%s %s HTTP/1.1\r\nHost: x\r\n%s%s%s"
	             "Content-Length: %zu\r\nConnection: close\r\n\r\n",
	             method, path,
	             cookie ? "Cookie: hare=" : "", cookie ? cookie : "",
	             cookie ? "\r\n" : "", blen);
	while (sent < (size_t)n) {
		ssize_t w = write(fd, head + sent, (size_t)n - sent);
		if (w <= 0) break;
		sent += (size_t)w;
	}
	sent = 0;
	while (sent < blen) {
		ssize_t w = write(fd, (const char *)body + sent, blen - sent);
		if (w <= 0) break;
		sent += (size_t)w;
	}
	while (got + 1 < sizeof resp) {
		ssize_t r = recv(fd, resp + got, sizeof resp - got - 1, 0);
		if (r <= 0) break;
		got += (size_t)r;
		resp[got] = '\0';
		if (complete(resp, got)) break;
	}
	resp[got] = '\0';
	close(fd);
	sscanf(resp, "HTTP/1.1 %d", &status);
	if (outbody) {
		const char *b = strstr(resp, "\r\n\r\n");
		snprintf(outbody, outn, "%s", b ? b + 4 : "");
	}
	/* Stash a session cookie if one was handed out. */
	{
		const char *sc = strstr(resp, "Set-Cookie: hare=");
		if (sc) {
			sc += 17;
			snprintf(g_cookie, sizeof g_cookie, "%.*s",
			         (int)strcspn(sc, ";\r\n"), sc);
		}
	}
	return status;
}

/* Is this JSON, structurally?
 *
 * The check used to look for substrings - strstr(body, "\"roms\"") - and
 * passed with flying colors over a reply that no parser would accept: a
 * hand-counted string literal had swallowed the opening bracket, so the
 * listing read "entries":{...},{...}] and the page died on it. A check that
 * looks for words in a document it never parses is checking that the words
 * are there, which is not the claim being made.
 *
 * Not a full parser: brackets and braces balanced, in order, ignoring
 * anything inside a string. That is enough to catch every way a hand-built
 * emitter goes wrong, which is by dropping or doubling a delimiter. */
static bool json_ok(const char *s)
{
	int depth = 0;
	bool instr = false;

	if (!s || *s != '{') return false;
	for (; *s; s++) {
		if (instr) {
			if (*s == '\\' && s[1]) s++;
			else if (*s == '"') instr = false;
			continue;
		}
		if (*s == '"') { instr = true; continue; }
		if (*s == '{' || *s == '[') depth++;
		else if (*s == '}' || *s == ']') { if (--depth < 0) return false; }
	}
	return depth == 0 && !instr;
}

/* An "entries" array, opened with a bracket rather than whatever else. */
static bool has_array(const char *s, const char *key)
{
	char pat[64];

	snprintf(pat, sizeof pat, "\"%s\":[", key);
	return strstr(s, pat) != NULL;
}

static int get(const char *path, const char *cookie)
{
	return req("GET", path, cookie, NULL, 0, NULL, 0);
}
static int post(const char *path, const char *cookie)
{
	return req("POST", path, cookie, NULL, 0, NULL, 0);
}

/* ---- a small tree to serve --------------------------------------------- */

static void mkfile(const char *path, const char *text)
{
	FILE *f = fopen(path, "wb");
	if (f) { fputs(text, f); fclose(f); }
}

static void build_tree(void)
{
	char p[256];

	snprintf(g_root, sizeof g_root, "/tmp/tortos-hare-%ld", (long)getpid());
	snprintf(g_card, sizeof g_card, "%s/card", g_root);
	snprintf(g_roms, sizeof g_roms, "%s/card/Roms", g_root);
	snprintf(g_web,  sizeof g_web,  "%s/web", g_root);
	snprintf(g_shared, sizeof g_shared, "%s/shared", g_root);

	mkdir(g_root, 0777);
	mkdir(g_card, 0777);
	mkdir(g_roms, 0777);
	mkdir(g_web, 0777);
	mkdir(g_shared, 0777);
	/* ChaOS 2.7.3: states in Saves/States/ */
	snprintf(p, sizeof p, "%s/Saves", g_card);              mkdir(p, 0777);
	snprintf(p, sizeof p, "%s/Saves/States", g_card);       mkdir(p, 0777);
	snprintf(p, sizeof p, "%s/Saves/States/NES", g_card);   mkdir(p, 0777);
	snprintf(p, sizeof p, "%s/Saves/States/NES/Contra.state", g_card);
	mkfile(p, "STATEDATA");
	/* A .cfg in among the states: no_cfg still keeps it out. */
	snprintf(p, sizeof p, "%s/Saves/States/cheevos.cfg", g_card);
	mkfile(p, "1447\t6850\ts\n");
	snprintf(p, sizeof p, "%s/Bios", g_card);   mkdir(p, 0777);
	snprintf(p, sizeof p, "%s/Saves", g_card);  mkdir(p, 0777);
	snprintf(p, sizeof p, "%s/NES", g_roms);    mkdir(p, 0777);
	snprintf(p, sizeof p, "%s/NES/Contra.nes", g_roms); mkfile(p, "ROMDATA");
	snprintf(p, sizeof p, "%s/index.html", g_web);      mkfile(p, "<h1>hare</h1>");
	/* Outside every root, and the thing an escape would be aiming at. */
	snprintf(p, sizeof p, "%s/secret.txt", g_card);     mkfile(p, "TOPSECRET");
}

static void rmtree(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (!d) return;
	while ((e = readdir(d))) {
		char full[512];
		struct stat st;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
		if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) rmtree(full);
		else remove(full);
	}
	closedir(d);
	rmdir(dir);
}

/* ChaOS: what /api/cover hands the launcher */
static int  g_cv_calls;
static bool g_cv_refuse, g_cv_had_file;
static long g_cv_file_len;
static char g_cv_rom[600], g_cv_url[600];

static bool cover_stub(const char *rom, const char *url, const char *file,
                       char *out, size_t on, char *why, size_t wn)
{
	struct stat st;

	g_cv_calls++;
	snprintf(g_cv_rom, sizeof g_cv_rom, "%s", rom);
	snprintf(g_cv_url, sizeof g_cv_url, "%s", url ? url : "");
	g_cv_had_file = file != NULL;
	g_cv_file_len = file && stat(file, &st) == 0 ? (long)st.st_size : -1;
	if (g_cv_refuse) { snprintf(why, wn, "that is not a picture"); return false; }
	snprintf(out, on, "%s", rom);
	return true;
}

int main(void)
{
	char body[4096];
	char pin[8];

	build_tree();
	printf("hare: the routes, and who may use them\n");

	if (!serve_up()) {
		printf("  FAIL: the server did not start\n");
		rmtree(g_root);
		return 1;
	}
	snprintf(pin, sizeof pin, "%s", hare_pin());
	CHECK(strlen(pin) == 4, "the PIN is \"%s\", wanted four digits", pin);
	{
		int i, digits = 0;
		for (i = 0; pin[i]; i++) if (pin[i] >= '0' && pin[i] <= '9') digits++;
		CHECK(digits == 4, "the PIN is not four digits");
	}

	printf("  the page is reachable without a PIN, because it IS the prompt:\n");
	CHECK(get("/", NULL) == 200, "the page was not served");

	printf("  nothing else is:\n");
	{
		/* Every route, unauthenticated. A 401 each. This is the check that
		 * fails the day somebody adds an endpoint and forgets the session
		 * test - which is why it lists them rather than sampling. */
		CHECK(get("/api/list", NULL) == 401, "listing the roots needed no PIN");
		CHECK(get("/api/list?p=roms", NULL) == 401, "listing ROMs needed no PIN");
		CHECK(get("/api/file?p=roms/NES/Contra.nes", NULL) == 401,
		      "DOWNLOADING A ROM NEEDED NO PIN");
		CHECK(req("PUT", "/api/file?p=roms/NES/x.nes", NULL, "X", 1, NULL, 0) == 401,
		      "UPLOADING NEEDED NO PIN");
		CHECK(post("/api/delete?p=roms/NES/Contra.nes", NULL) == 401,
		      "DELETING NEEDED NO PIN");
		CHECK(post("/api/rename?p=roms/NES/Contra.nes&to=x", NULL) == 401,
		      "RENAMING NEEDED NO PIN");
		CHECK(post("/api/mkdir?p=roms/NES/sub", NULL) == 401,
		      "MAKING A FOLDER NEEDED NO PIN");
		/* And the file is still there. */
		{
			char p[256];
			struct stat st;
			snprintf(p, sizeof p, "%s/NES/Contra.nes", g_roms);
			CHECK(stat(p, &st) == 0, "an unauthenticated call deleted the ROM");
		}
	}

	printf("  a wrong PIN is refused, and a right one is not:\n");
	CHECK(req("POST", "/api/auth", NULL, "0000", 4, NULL, 0) == 401 ||
	      !strcmp(pin, "0000"), "a wrong PIN was accepted");
	g_cookie[0] = '\0';
	CHECK(req("POST", "/api/auth", NULL, pin, 4, NULL, 0) == 200,
	      "the right PIN was refused");
	CHECK(g_cookie[0] != '\0', "no session cookie came back");
	CHECK(strlen(g_cookie) == 32, "the session token is %zu chars, wanted 32",
	      strlen(g_cookie));

	printf("  a made-up cookie is not a session:\n");
	CHECK(get("/api/list", "00000000000000000000000000000000") == 401,
	      "a guessed token was accepted");
	CHECK(get("/api/list", "short") == 401, "a short token was accepted");

	printf("  with a session, the routes work:\n");
	{
		CHECK(req("GET", "/api/list", g_cookie, NULL, 0, body, sizeof body) == 200,
		      "listing the roots failed");
		CHECK(json_ok(body), "the roots listing is not valid JSON: %s", body);
		CHECK(has_array(body, "entries"),
		      "entries is not an array: %s", body);
		CHECK(strstr(body, "\"roms\"") && strstr(body, "\"bios\"") &&
		      strstr(body, "\"saves\""), "the roots listing is wrong: %s", body);

		CHECK(req("GET", "/api/list?p=roms/NES", g_cookie, NULL, 0,
		          body, sizeof body) == 200, "listing NES failed");
		CHECK(json_ok(body), "the NES listing is not valid JSON: %s", body);
		CHECK(has_array(body, "entries"), "entries is not an array: %s", body);
		CHECK(strstr(body, "Contra.nes") != NULL,
		      "the ROM is missing from the listing: %s", body);

		/* A name with the characters JSON cares about, which is the other way
		 * a hand-built emitter breaks: unescaped, the reply stops parsing. */
		{
			char p[512];
			snprintf(p, sizeof p, "%s/NES/quote\"back\\slash.nes", g_roms);
			mkfile(p, "X");
			CHECK(req("GET", "/api/list?p=roms/NES", g_cookie, NULL, 0,
			          body, sizeof body) == 200, "listing after odd name failed");
			CHECK(json_ok(body),
			      "a name with a quote or backslash broke the JSON: %s", body);
			remove(p);
		}

		CHECK(req("GET", "/api/file?p=roms/NES/Contra.nes", g_cookie, NULL, 0,
		          body, sizeof body) == 200, "download failed");
		CHECK(!strcmp(body, "ROMDATA"), "downloaded \"%s\"", body);

		CHECK(req("PUT", "/api/file?p=roms/NES/New.nes", g_cookie,
		          "NEWROM", 6, NULL, 0) == 200, "upload failed");
		{
			char p[256];
			struct stat st;
			snprintf(p, sizeof p, "%s/NES/New.nes", g_roms);
			CHECK(stat(p, &st) == 0 && st.st_size == 6,
			      "the upload did not land");
			/* The part-file is renamed, not left behind. */
			snprintf(p, sizeof p, "%s/NES/New.nes.part", g_roms);
			CHECK(stat(p, &st) != 0, "a part-file was left behind");
		}

		CHECK(post("/api/rename?p=roms/NES/New.nes&to=Renamed.nes", g_cookie) == 200,
		      "rename failed");
		CHECK(post("/api/delete?p=roms/NES/Renamed.nes", g_cookie) == 200,
		      "delete failed");
	}

	/* ChaOS: a game's cover from the page. The device's own part (decoding,
	 * following links) is tools/cover-check.c; here, the route: what reaches
	 * the callback, and what never does. */
	printf("  a cover from the page (ChaOS):\n");
	{
		char body[512];
		const char png[] = "\x89PNG fake bytes";

		CHECK(req("POST", "/api/cover?p=roms/NES/Contra.nes", g_cookie, png, sizeof png - 1,
		          NULL, 0) == 404, "no cover callback answers 404");
		hare_set_cover(cover_stub);
		CHECK(req("POST", "/api/cover?p=roms/NES/Contra.nes", g_cookie, png, sizeof png - 1,
		          NULL, 0) == 200, "a picture sent is taken");
		CHECK(g_cv_calls == 1 && !g_cv_url[0] && g_cv_file_len == (long)sizeof png - 1,
		      "and the callback has it as a file, all of it: %ld", g_cv_file_len);
		snprintf(body, sizeof body, "%s/NES/Contra.nes", g_roms);
		CHECK(!strcmp(g_cv_rom, body), "for the game named: %s", g_cv_rom);
		CHECK(post("/api/cover?p=roms/NES/Contra.nes&url=https%3A%2F%2Fexample.itch.io%2Fgame",
		           g_cookie) == 200, "a link is taken");
		CHECK(!strcmp(g_cv_url, "https://example.itch.io/game") && !g_cv_had_file,
		      "and the callback has it decoded, with no file: %s", g_cv_url);
		CHECK(post("/api/cover?p=roms/NES/Contra.nes", g_cookie) == 400,
		      "neither a picture nor a link is refused");
		g_cv_refuse = true;
		CHECK(req("POST", "/api/cover?p=roms/NES/Contra.nes&url=https%3A%2F%2Fx.example%2Fa",
		          g_cookie, NULL, 0, body, sizeof body) == 422 && strstr(body, "not a picture"),
		      "the callback's no comes back with its why: %s", body);
		g_cv_refuse = false;
		g_cv_calls = 0;
		CHECK(post("/api/cover?p=roms/../../etc/passwd&url=https%3A%2F%2Fx.example%2Fa",
		           g_cookie) == 403 && g_cv_calls == 0, "a path that climbs out never reaches it");
		CHECK(post("/api/cover?p=roms/NES/Contra.nes&url=https%3A%2F%2Fx.example%2Fa", NULL) == 401 &&
		      g_cv_calls == 0, "nor does a request without a session");
		hare_set_cover(NULL);
	}

	printf("  and a session does not let a path climb out:\n");
	{
		/* xfer_resolve already refuses these; this proves the ROUTES ask it,
		 * which is a different claim and the one that regresses. */
		CHECK(get("/api/file?p=../secret.txt", g_cookie) == 403,
		      "read a file outside every root");
		CHECK(get("/api/file?p=roms/../../secret.txt", g_cookie) == 403,
		      "climbed out of a root");
		CHECK(get("/api/list?p=roms/..", g_cookie) == 403, "listed above a root");
		CHECK(post("/api/delete?p=roms/../../secret.txt", g_cookie) == 403,
		      "DELETED A FILE OUTSIDE EVERY ROOT");
		{
			char p[256];
			struct stat st;
			snprintf(p, sizeof p, "%s/secret.txt", g_card);
			CHECK(stat(p, &st) == 0, "the file outside the roots was deleted");
		}
		/* A rename names a sibling. If it could name a path, it could move a
		 * file into another root - or out of all of them. */
		CHECK(post("/api/rename?p=roms/NES/Contra.nes&to=../../escaped", g_cookie)
		      != 200, "a rename escaped its directory");
		CHECK(post("/api/rename?p=roms/NES/Contra.nes&to=%2e%2e%2fescaped",
		           g_cookie) != 200, "an encoded rename escaped its directory");
		CHECK(post("/api/rename?p=roms/NES/Contra.nes&to=sub%2fx", g_cookie)
		      != 200, "a rename carried a separator");
	}

	printf("  save states are reachable and the config beside them is not:\n");
	{
		CHECK(req("GET", "/api/file?p=states/NES/Contra.state", g_cookie,
		          NULL, 0, body, sizeof body) == 200,
		      "a save state could not be fetched");
		CHECK(!strcmp(body, "STATEDATA"), "the state came back as \"%s\"", body);
		CHECK(get("/api/file?p=states/cheevos.cfg", g_cookie) == 403,
		      "READ THE UNLOCK STORE THAT SITS BESIDE THE SAVE STATES");
		CHECK(post("/api/delete?p=states/cheevos.cfg", g_cookie) == 403,
		      "DELETED THE ONLY RECORD OF UNSUBMITTED UNLOCKS");
		{
			char p[512];
			struct stat st;
			snprintf(p, sizeof p, "%s/Saves/States/cheevos.cfg", g_card);
			CHECK(stat(p, &st) == 0, "cheevos.cfg was deleted");
		}
	}

	/* A body read back by its handler, whole: the art routes stream theirs to
	 * a file and read it in the second call. The file was still open then, its
	 * last bytes still buffered, so a small body arrived empty - a console's
	 * whole cover list, 2026-10-05 - and a large one short by its tail. One
	 * small and one past a stdio buffer, to catch both. */
	printf("  a body is all there when its handler reads it:\n");
	{
		static char big[100000];
		char resp[256];
		size_t i;

		hare_set_art(NULL, art_seen, NULL, NULL);
		CHECK(req("POST", "/api/art/match?s=NES", g_cookie, "abc\ndef", 7,
		          resp, sizeof resp) == 200 && g_art_seen == 7,
		      "a 7-byte body reached the handler as %zu bytes", g_art_seen);
		for (i = 0; i < sizeof big; i++) big[i] = (char)('a' + i % 26);
		CHECK(req("POST", "/api/art/match?s=NES", g_cookie, big, sizeof big,
		          resp, sizeof resp) == 200 && g_art_seen == sizeof big,
		      "a %zu-byte body reached the handler as %zu bytes", sizeof big, g_art_seen);
		hare_set_art(NULL, NULL, NULL, NULL);
	}

	/* Music listed as the page draws it: an album marked as one with its
	 * cover, an artist with their albums' covers. Two covers for the artist,
	 * because the second is the one that went out as seven bytes of garbage
	 * on 2026-10-05 and left a folder of artists unopenable. */
	printf("  Music's albums and artists come with their covers:\n");
	{
		static const char *const DIRS[] = {
			"Music", "Music/.media", "Music/Flat", "Music/Band", "Music/Band/.media",
			"Music/Band/One", "Music/Band/Two",
		};
		static const char *const FILES[] = {
			"Music/Flat/01 A.mp3", "Music/.media/Flat.jpg",
			"Music/Band/One/01 B.mp3", "Music/Band/Two/01 C.mp3",
			"Music/Band/.media/One.jpg", "Music/Band/.media/Two.png",
		};
		char p[512], body[4096];
		size_t i;

		for (i = 0; i < sizeof DIRS / sizeof DIRS[0]; i++) {
			snprintf(p, sizeof p, "%s/%s", g_card, DIRS[i]);
			mkdir(p, 0777);
		}
		for (i = 0; i < sizeof FILES / sizeof FILES[0]; i++) {
			snprintf(p, sizeof p, "%s/%s", g_card, FILES[i]);
			mkfile(p, "X");
		}
		CHECK(req("GET", "/api/list?p=music", g_cookie, NULL, 0, body, sizeof body) == 200,
		      "listing Music failed");
		CHECK(json_ok(body), "the Music listing is not valid JSON: %s", body);
		CHECK(strstr(body, "\"album\":true,\"cover\":\"music/.media/Flat.jpg\"") != NULL,
		      "the album and its cover: %s", body);
		CHECK(strstr(body, "\"covers\":[\"music/Band/.media/One.jpg\","
		                   "\"music/Band/.media/Two.png\"]") != NULL,
		      "the artist and both albums' covers, in order: %s", body);
		for (i = sizeof FILES / sizeof FILES[0]; i-- > 0; ) {
			snprintf(p, sizeof p, "%s/%s", g_card, FILES[i]);
			remove(p);
		}
		for (i = sizeof DIRS / sizeof DIRS[0]; i-- > 1; ) {
			snprintf(p, sizeof p, "%s/%s", g_card, DIRS[i]);
			rmdir(p);
		}
	}

	/* A folder as big as real ones get, whole. The listing was one 256 KB
	 * reply, and a folder past that would not open: a full SNES set with
	 * covers on Reddit, 2026-11-13. A game with a cover is about 180 bytes and
	 * an artist with four albums' covers about 290, so both of these are well
	 * past the old limit: 3,500 games, a full No-Intro SNES set, and 1,500
	 * artists. Each must be listed once, with its cover. */
	printf("  a full set of games, and a big Music folder, list whole:\n");
	{
		enum { GAMES = 3500, ARTISTS = 1500, ALBUMS = 4 };
		static unsigned char seen[GAMES > ARTISTS ? GAMES : ARTISTS];
		const size_t bodyn = 4 * 1024 * 1024;
		char *body = malloc(bodyn), p[512], want[1024], *at;
		int i, k, n, once;

		snprintf(p, sizeof p, "%s/SNES", g_roms);         mkdir(p, 0777);
		snprintf(p, sizeof p, "%s/SNES/.media", g_roms);  mkdir(p, 0777);
		for (i = 0; i < GAMES; i++) {
			snprintf(p, sizeof p, "%s/SNES/Super Test Game %04d (USA).sfc", g_roms, i);
			mkfile(p, "X");
			snprintf(p, sizeof p, "%s/SNES/.media/Super Test Game %04d (USA).png", g_roms, i);
			mkfile(p, "X");
		}
		CHECK(body && req("GET", "/api/list?p=roms/SNES", g_cookie, NULL, 0,
		                  body, bodyn) == 200, "listing %d games failed", GAMES);
		CHECK(body && strlen(body) > 256 * 1024,
		      "the games listing is %zu bytes, not past the old 256 KB",
		      body ? strlen(body) : 0);
		CHECK(body && json_ok(body), "the games listing is not valid JSON");
		memset(seen, 0, sizeof seen);
		for (at = body; at && (at = strstr(at, "{\"name\":\"Super Test Game ")); at++) {
			if (sscanf(at, "{\"name\":\"Super Test Game %d", &k) != 1 ||
			    k < 0 || k >= GAMES) continue;
			n = snprintf(want, sizeof want,
			             "{\"name\":\"Super Test Game %04d (USA).sfc\","
			             "\"path\":\"roms/SNES/Super Test Game %04d (USA).sfc\","
			             "\"cover\":\"roms/SNES/.media/Super Test Game %04d (USA).png\","
			             "\"dir\":false,", k, k, k);
			if (!strncmp(at, want, (size_t)n) && seen[k] < 255) seen[k]++;
		}
		for (i = 0, once = 0; i < GAMES; i++) once += seen[i] == 1;
		CHECK(once == GAMES, "%d of %d games were listed once with their cover",
		      once, GAMES);

		snprintf(p, sizeof p, "%s/Music", g_card);  mkdir(p, 0777);
		for (i = 0; i < ARTISTS; i++) {
			snprintf(p, sizeof p, "%s/Music/Test Artist %04d", g_card, i);
			mkdir(p, 0777);
			snprintf(p, sizeof p, "%s/Music/Test Artist %04d/.media", g_card, i);
			mkdir(p, 0777);
			for (k = 1; k <= ALBUMS; k++) {
				snprintf(p, sizeof p, "%s/Music/Test Artist %04d/Album %d", g_card, i, k);
				mkdir(p, 0777);
				snprintf(p, sizeof p, "%s/Music/Test Artist %04d/.media/Album %d.jpg",
				         g_card, i, k);
				mkfile(p, "X");
			}
		}
		CHECK(body && req("GET", "/api/list?p=music", g_cookie, NULL, 0,
		                  body, bodyn) == 200, "listing %d artists failed", ARTISTS);
		CHECK(body && strlen(body) > 256 * 1024,
		      "the Music listing is %zu bytes, not past the old 256 KB",
		      body ? strlen(body) : 0);
		CHECK(body && json_ok(body), "the Music listing is not valid JSON");
		memset(seen, 0, sizeof seen);
		for (at = body; at && (at = strstr(at, "{\"name\":\"Test Artist ")); at++) {
			if (sscanf(at, "{\"name\":\"Test Artist %d", &k) != 1 ||
			    k < 0 || k >= ARTISTS) continue;
			n = snprintf(want, sizeof want,
			             "{\"name\":\"Test Artist %04d\",\"path\":\"music/Test Artist %04d\","
			             "\"covers\":[\"music/Test Artist %04d/.media/Album 1.jpg\","
			             "\"music/Test Artist %04d/.media/Album 2.jpg\","
			             "\"music/Test Artist %04d/.media/Album 3.jpg\","
			             "\"music/Test Artist %04d/.media/Album 4.jpg\"],\"dir\":true,",
			             k, k, k, k, k, k);
			if (!strncmp(at, want, (size_t)n) && seen[k] < 255) seen[k]++;
		}
		for (i = 0, once = 0; i < ARTISTS; i++) once += seen[i] == 1;
		CHECK(once == ARTISTS,
		      "%d of %d artists were listed once with their four covers", once, ARTISTS);

		free(body);
		snprintf(p, sizeof p, "%s/SNES", g_roms);  rmtree(p);
		for (i = 0; i < ARTISTS; i++) {
			snprintf(p, sizeof p, "%s/Music/Test Artist %04d", g_card, i);
			rmtree(p);
		}
	}

	printf("  deleting a folder with what is in it, where that is allowed:\n");
	{
		char p[512], body[1024];
		struct stat st;
		FILE *f;
		int i;

		snprintf(p, sizeof p, "%s/Music/Artist", g_card);          mkdir(p, 0777);
		snprintf(p, sizeof p, "%s/Music/Artist/Album", g_card);    mkdir(p, 0777);
		snprintf(p, sizeof p, "%s/Music/Artist/Album/01 A.mp3", g_card);
		if ((f = fopen(p, "w"))) fclose(f);
		snprintf(p, sizeof p, "%s/Music/Artist/Album/02 B.mp3", g_card);
		if ((f = fopen(p, "w"))) fclose(f);
		snprintf(p, sizeof p, "%s/NES/Kept.nes", g_roms);
		if ((f = fopen(p, "w"))) fclose(f);

		CHECK(req("GET", "/api/count?p=music/Artist", g_cookie, NULL, 0, body, sizeof body) == 200 &&
		      json_ok(body) && strstr(body, "\"files\":2") && strstr(body, "\"folders\":1") &&
		      strstr(body, "\"rule\":\"all\""),
		      "what an artist's folder holds, and that it may go whole: %s", body);
		CHECK(post("/api/delete?p=music/Artist", g_cookie) == 409,
		      "a full folder went without all=1");
		CHECK(post("/api/delete?p=music/Artist&all=1", g_cookie) == 200,
		      "an artist's folder did not go whole");
		snprintf(p, sizeof p, "%s/Music/Artist", g_card);
		CHECK(stat(p, &st) != 0, "the artist's folder is still there");

		CHECK(req("GET", "/api/count?p=roms/NES", g_cookie, NULL, 0, body, sizeof body) == 200 &&
		      strstr(body, "\"rule\":\"empty\""), "a console's folder is empty-only: %s", body);
		CHECK(post("/api/delete?p=roms/NES&all=1", g_cookie) == 409,
		      "A WHOLE CONSOLE'S GAMES WENT IN ONE CLICK");
		snprintf(p, sizeof p, "%s/NES/Kept.nes", g_roms);
		CHECK(stat(p, &st) == 0, "a game went with the refused console folder");

		CHECK(post("/api/delete?p=music", g_cookie) == 403, "an empty root was deleted");
		snprintf(p, sizeof p, "%s/Music", g_card);
		CHECK(stat(p, &st) == 0, "the Music folder is gone");
		CHECK(post("/api/delete?p=roms&all=1", g_cookie) == 403, "THE ROM ROOT WAS DELETED");

		/* Past the limit it is asked for in parts, and nothing is touched. */
		snprintf(p, sizeof p, "%s/Music/Big", g_card);             mkdir(p, 0777);
		for (i = 0; i <= HARE_DELETE_MAX; i++) {
			snprintf(p, sizeof p, "%s/Music/Big/%04d.mp3", g_card, i);
			if ((f = fopen(p, "w"))) fclose(f);
		}
		CHECK(post("/api/delete?p=music/Big&all=1", g_cookie) == 413,
		      "a folder past the limit was deleted");
		snprintf(p, sizeof p, "%s/Music/Big/0000.mp3", g_card);
		CHECK(stat(p, &st) == 0, "a refused folder lost files");
	}

    CHECK(get("/api/update",g_cookie)==404, "legacy firmware route survived");
    CHECK(get("/api/self",g_cookie)==404, "legacy self-update route survived");
    CHECK(req("PUT","/api/update",g_cookie,"X",1,NULL,0)==404, "obsolete update upload allowed");
    CHECK(post("/api/self?do=install",g_cookie)==404, "obsolete update install allowed");

	printf("  the lockout, which is what makes four digits a lock:\n");
	{
		char wrong[5];
		int i, last = 0;

		/* A PIN that is definitely not the right one. */
		snprintf(wrong, sizeof wrong, "%04d",
		         (atoi(pin) + 1) % 10000);
		for (i = 0; i < 6; i++)
			last = req("POST", "/api/auth", NULL, wrong, 4, NULL, 0);
		CHECK(last == 429, "after six wrong PINs the answer was %d, wanted 429",
		      last);
		/* And the right PIN is refused too while locked out - otherwise the
		 * lockout is advice rather than a lock. */
		CHECK(req("POST", "/api/auth", NULL, pin, 4, NULL, 0) == 429,
		      "the lockout let the right PIN through, so it only slows a "
		      "guesser down between attempts");
	}

	printf("  closing the screen takes the whole thing down:\n");
	serve_down();
	CHECK(hare_port() == 0, "still listening after stop");
	CHECK(hare_pin()[0] == '\0', "the PIN outlived the screen");

	rmtree(g_root);
	if (failures) { printf("\n%d check(s) failed\n", failures); return 1; }
	printf("\nok: every check passed\n");
	return 0;
}
