/*************************************************************************
 *
 * Copyright (C) 2018-2025 Ruilin Peng (Nick) <pymumu@gmail.com>.
 *
 * smartdns is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * smartdns is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#define _GNU_SOURCE

#include "geosite.h"
#include "dns_conf_group.h"
#include "domain_rule.h"
#include "domain_set.h"
#include "smartdns/dns_cache.h"
#include "smartdns/domain_match.h"
#include "smartdns/lib/idna.h"
#include "smartdns/lib/stringutil.h"
#include "smartdns/tlog.h"
#include "smartdns/util.h"

#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <sys/eventfd.h>
#endif

#ifdef USE_CURL
#include <curl/curl.h>
static _Thread_local int binary_transfer;
static int binary_db_stopping(void);
static int binary_db_progress(void *context, curl_off_t total, curl_off_t done, curl_off_t upload_total,
							  curl_off_t upload_done)
{
	(void)context;
	(void)total;
	(void)done;
	(void)upload_total;
	(void)upload_done;
	return binary_db_stopping();
}
#endif


#ifndef SMARTDNS_VERSION
#ifdef COMMIT_VERSION
#define SMARTDNS_VERSION_STR COMMIT_VERSION
#else
#define SMARTDNS_VERSION_STR "unknown"
#endif
#else
#define SMARTDNS_VERSION_STR SMARTDNS_VERSION
#endif

/* Geosite feature build timestamp, returns e.g. "geosite-mod-202604031335" */
const char *geosite_build_version(void)
{
	static char ver[48] = {0};
	if (ver[0] == 0) {
		char s_month[5];
		int month = 0, day = 0, year = 0, hour = 0, min = 0;
		static const char *month_names = "JanFebMarAprMayJunJulAugSepOctNovDec";
		sscanf(__DATE__, "%4s %d %d", s_month, &day, &year);
		month = (strstr(month_names, s_month) - month_names) / 3;
		sscanf(__TIME__, "%d:%d", &hour, &min);
		snprintf(ver, sizeof(ver), "geosite-mod-%.4d%.2d%.2d%.2d%.2d", year, month + 1, day, hour, min);
	}
	return ver;
}

/* Log libcurl and libssl versions with static/dynamic linkage info */
static void _geosite_log_lib_versions(void)
{
#ifdef USE_CURL
	tlog(TLOG_NOTICE, "geosite: %s (%s)", curl_version(),
#ifdef USE_CURL_STATIC
		"static"
#else
		"dynamic"
#endif
	);
#else
	tlog(TLOG_NOTICE, "geosite: libcurl not available");
#endif
}

struct geosite_dat_table geosite_dat_table;
struct geosite_set_table geosite_set_table;

/* Global geosite-updater configuration with defaults */
static struct geosite_updater_config geosite_updater = {
	.default_interval = GEOSITE_DEFAULT_UPDATE_INTERVAL,
	.diff_algo = GEOSITE_DIFF_MTIME,
	.use_etag = 0,
	.user_agent = "smartdns/" SMARTDNS_VERSION_STR,
	.data_dir = "",
	.http_timeout = 300,
	.http_retry = 2,
	.http_retry_interval = 3,
};

const struct geosite_updater_config *geosite_get_updater_config(void)
{
	return &geosite_updater;
}

/* Resolve a geosite dat relative file path to absolute path.
 * Uses the same logic as _config_geosite_dat():
 *   - Absolute path (/xxx): returned as-is
 *   - Relative path (./ or ../): resolved relative to data_dir
 *   - Bare filename: resolved relative to data_dir
 * Returns the resolved path in 'resolved_path' buffer (size: 'path_len').
 * Returns NULL on error, resolved_path on success. */
const char *geosite_resolve_dat_path(const char *file, char *resolved_path, size_t path_len)
{
	char resolved_data_dir[PATH_MAX] = {0};

	if (path_len < 1) {
		return NULL;
	}

	/* Determine data_dir (same logic as _config_geosite_dat) */
	if (geosite_updater.data_dir[0]) {
		safe_strncpy(resolved_data_dir, geosite_updater.data_dir, sizeof(resolved_data_dir));
	} else {
		char cwd[PATH_MAX];
		if (getcwd(cwd, sizeof(cwd)) != NULL) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
			snprintf(resolved_data_dir, sizeof(resolved_data_dir), "%s/data", cwd);
#pragma GCC diagnostic pop
			resolved_data_dir[sizeof(resolved_data_dir) - 2] = '\0';
		} else {
			safe_strncpy(resolved_data_dir, dns_conf_get_data_dir(), sizeof(resolved_data_dir));
		}
	}

	/* Resolve file path */
	if (file[0] == '/') {
		/* Absolute path — use directly */
		safe_strncpy(resolved_path, file, path_len);
	} else if (file[0] == '.' && (file[1] == '/' || file[1] == '\0' ||
	                              (file[1] == '.' && file[2] == '/'))) {
		/* Relative path (./ or ../) — join with data-dir */
		if (file[1] == '.' && file[2] == '/') {
			snprintf(resolved_path, path_len, "%s/%s", resolved_data_dir, file);
		} else if (file[1] == '/') {
			snprintf(resolved_path, path_len, "%s/%s", resolved_data_dir, file + 2);
		} else {
			/* just "." */
			safe_strncpy(resolved_path, resolved_data_dir, path_len);
		}
	} else {
		/* Bare filename (no path separator) — data-dir + filename */
		snprintf(resolved_path, path_len, "%s/%s", resolved_data_dir, file);
	}

	return resolved_path;
}

static LIST_HEAD(geosite_domain_rule_list);

#ifdef __linux__
/* Async download eventfd — signals main thread when download completes */
static int geosite_download_efd = -1;
#endif

#define MAX_LINE_LEN 4096
#define GEOSITE_MAX_FILE_SIZE (64 * 1024 * 1024)
#define GEOSITE_DB_MAX_FILE_SIZE (128 * 1024 * 1024)

static pthread_mutex_t geosite_error_lock = PTHREAD_MUTEX_INITIALIZER;
static char geosite_commit_error[256];

static void _geosite_set_error_impl(const char *fmt, va_list ap, int only_if_empty)
{
	pthread_mutex_lock(&geosite_error_lock);
	if (!only_if_empty || geosite_commit_error[0] == '\0') {
		vsnprintf(geosite_commit_error, sizeof(geosite_commit_error), fmt, ap);
	}
	pthread_mutex_unlock(&geosite_error_lock);
}

static void _geosite_set_error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	_geosite_set_error_impl(fmt, ap, 0);
	va_end(ap);
}

static void _geosite_set_error_default(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	_geosite_set_error_impl(fmt, ap, 1);
	va_end(ap);
}

static void _geosite_error_reset(void)
{
	pthread_mutex_lock(&geosite_error_lock);
	geosite_commit_error[0] = '\0';
	pthread_mutex_unlock(&geosite_error_lock);
}

void geosite_last_error(char *buf, size_t len)
{
	if (!buf || len == 0) return;
	pthread_mutex_lock(&geosite_error_lock);
	snprintf(buf, len, "%s", geosite_commit_error);
	geosite_commit_error[0] = '\0';
	pthread_mutex_unlock(&geosite_error_lock);
}

static pthread_t geosite_main_thread;
static int geosite_main_ready;
static int geosite_main_started;
static void _geosite_cancel_jobs(void);
static int _geosite_request_commit(const char *, const char *, int, int);
static int geosite_replaying;
int geosite_is_replaying(void)
{
	return geosite_replaying;
}
static struct geosite_dat *geosite_candidate_dat;
static const char *geosite_candidate_path;
static int geosite_candidate_allow_empty;
static const char *geosite_validating_name;
static int _geosite_reload_rules_internal(int skip_mtime_check);

/* CRC32 lookup table */
static uint32_t crc32_table[256];
static int crc32_table_initialized = 0;

static void _crc32_table_init(void)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t crc = i;
		for (int j = 0; j < 8; j++) {
			if (crc & 1)
				crc = (crc >> 1) ^ 0xEDB88320u;
			else
				crc >>= 1;
		}
		crc32_table[i] = crc;
	}
	crc32_table_initialized = 1;
}

static uint32_t _compute_crc32(const char *filepath)
{
	if (!crc32_table_initialized) {
		_crc32_table_init();
	}

	FILE *fp = fopen(filepath, "rb");
	if (fp == NULL) {
		return 0;
	}

	uint32_t crc = 0xFFFFFFFF;
	unsigned char buf[8192];
	size_t nread;
	while ((nread = fread(buf, 1, sizeof(buf), fp)) > 0) {
		for (size_t i = 0; i < nread; i++) {
			crc = (crc >> 8) ^ crc32_table[(crc ^ buf[i]) & 0xFF];
		}
	}
	fclose(fp);
	return crc ^ 0xFFFFFFFF;
}

/* Compute MD5 hash of a file, returns hex string (32 chars + NUL) */
static int _compute_md5(const char *filepath, char *hash_out, size_t hash_len)
{
	FILE *fp = fopen(filepath, "rb");
	if (fp == NULL) {
		return -1;
	}

	/* MD5 context (RFC 1321) */
	uint32_t state[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
	uint64_t count = 0;
	unsigned char buffer[64];

	/* MD5 transform */
#define F(x, y, z) (((x) & (y)) | ((~(x)) & (z)))
#define G(x, y, z) (((x) & (z)) | ((y) & (~(z))))
#define H(x, y, z) ((x) ^ (y) ^ (z))
#define I(x, y, z) ((y) ^ ((x) | (~(z))))
#define ROTL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

#define FF(a, b, c, d, x, s, ac) { (a) += F((b), (c), (d)) + (x) + (uint32_t)(ac); (a) = ROTL((a), (s)); (a) += (b); }
#define GG(a, b, c, d, x, s, ac) { (a) += G((b), (c), (d)) + (x) + (uint32_t)(ac); (a) = ROTL((a), (s)); (a) += (b); }
#define HH(a, b, c, d, x, s, ac) { (a) += H((b), (c), (d)) + (x) + (uint32_t)(ac); (a) = ROTL((a), (s)); (a) += (b); }
#define II(a, b, c, d, x, s, ac) { (a) += I((b), (c), (d)) + (x) + (uint32_t)(ac); (a) = ROTL((a), (s)); (a) += (b); }

	static const uint32_t T[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee,
		0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
		0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
		0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
		0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
		0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
		0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
		0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
		0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
		0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
		0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
		0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
		0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039,
		0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
		0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
		0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
	};
	static const int r[64] = {
		7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
		5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
		4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
		6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
	};
	static const int g[64] = {
		0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15,
		1,  6, 11,  0,  5, 10, 15,  4,  9, 14,  3,  8, 13,  2,  7, 12,
		5,  8, 11, 14,  1,  4,  7, 10, 13,  0,  3,  6,  9, 12, 15,  2,
		0,  7, 14,  5, 12,  3, 10,  1,  8, 15,  6, 13,  4, 11,  2,  9
	};

	/* Process file in 64-byte blocks */
	size_t buflen = 0;
	size_t nread;
	unsigned char readbuf[8192];
	while ((nread = fread(readbuf, 1, sizeof(readbuf), fp)) > 0) {
		const unsigned char *ptr = readbuf;
		size_t remaining = nread;
		while (remaining > 0) {
			size_t to_copy = 64 - buflen;
			if (to_copy > remaining) {
				to_copy = remaining;
			}
			memcpy(buffer + buflen, ptr, to_copy);
			buflen += to_copy;
			ptr += to_copy;
			remaining -= to_copy;
			count += to_copy;

			if (buflen == 64) {
				uint32_t x[16];
				for (int i = 0; i < 16; i++) {
					x[i] = (uint32_t)buffer[i * 4] | ((uint32_t)buffer[i * 4 + 1] << 8) |
						((uint32_t)buffer[i * 4 + 2] << 16) | ((uint32_t)buffer[i * 4 + 3] << 24);
				}
				uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
				for (int i = 0; i < 64; i++) {
					if (i < 16) { FF(a, b, c, d, x[g[i]], r[i], T[i]); }
					else if (i < 32) { GG(a, b, c, d, x[g[i]], r[i], T[i]); }
					else if (i < 48) { HH(a, b, c, d, x[g[i]], r[i], T[i]); }
					else { II(a, b, c, d, x[g[i]], r[i], T[i]); }
					uint32_t tmp = d; d = c; c = b; b = a; a = tmp;
				}
				state[0] += a; state[1] += b; state[2] += c; state[3] += d;
				buflen = 0;
			}
		}
	}
	fclose(fp);

	/* Padding */
	uint64_t bits = count * 8;
	buffer[buflen++] = 0x80;
	if (buflen > 56) {
		while (buflen < 64) buffer[buflen++] = 0;
		/* Process this padding block */
		uint32_t x[16];
		for (int i = 0; i < 16; i++) {
			x[i] = (uint32_t)buffer[i * 4] | ((uint32_t)buffer[i * 4 + 1] << 8) |
				((uint32_t)buffer[i * 4 + 2] << 16) | ((uint32_t)buffer[i * 4 + 3] << 24);
		}
		uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
		for (int i = 0; i < 64; i++) {
			if (i < 16) { FF(a, b, c, d, x[g[i]], r[i], T[i]); }
			else if (i < 32) { GG(a, b, c, d, x[g[i]], r[i], T[i]); }
			else if (i < 48) { HH(a, b, c, d, x[g[i]], r[i], T[i]); }
			else { II(a, b, c, d, x[g[i]], r[i], T[i]); }
			uint32_t tmp = d; d = c; c = b; b = a; a = tmp;
		}
		state[0] += a; state[1] += b; state[2] += c; state[3] += d;
		buflen = 0;
	}
	while (buflen < 56) buffer[buflen++] = 0;
	for (int i = 0; i < 8; i++) {
		buffer[56 + i] = (unsigned char)(bits >> (i * 8));
	}
	/* Process final block */
	uint32_t x[16];
	for (int i = 0; i < 16; i++) {
		x[i] = (uint32_t)buffer[i * 4] | ((uint32_t)buffer[i * 4 + 1] << 8) |
			((uint32_t)buffer[i * 4 + 2] << 16) | ((uint32_t)buffer[i * 4 + 3] << 24);
	}
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	for (int i = 0; i < 64; i++) {
		if (i < 16) { FF(a, b, c, d, x[g[i]], r[i], T[i]); }
		else if (i < 32) { GG(a, b, c, d, x[g[i]], r[i], T[i]); }
		else if (i < 48) { HH(a, b, c, d, x[g[i]], r[i], T[i]); }
		else { II(a, b, c, d, x[g[i]], r[i], T[i]); }
		uint32_t tmp = d; d = c; c = b; b = a; a = tmp;
	}
	state[0] += a; state[1] += b; state[2] += c; state[3] += d;

#undef F
#undef G
#undef H
#undef I
#undef ROTL
#undef FF
#undef GG
#undef HH
#undef II

	/* Convert to hex string */
	unsigned char digest[16];
	for (int i = 0; i < 4; i++) {
		digest[i * 4] = (unsigned char)(state[i]);
		digest[i * 4 + 1] = (unsigned char)(state[i] >> 8);
		digest[i * 4 + 2] = (unsigned char)(state[i] >> 16);
		digest[i * 4 + 3] = (unsigned char)(state[i] >> 24);
	}

	if (hash_len < 33) {
		return -1;
	}
	for (int i = 0; i < 16; i++) {
		snprintf(hash_out + i * 2, 3, "%02x", digest[i]);
	}
	hash_out[32] = '\0';
	return 0;
}

/* Compute file hash based on configured algorithm, store as hex string in dat->file_hash */
static int _compute_file_hash(const char *filepath, enum geosite_diff_algo algo, char *hash_out, size_t hash_len)
{
	switch (algo) {
	case GEOSITE_DIFF_CRC32: {
		uint32_t crc = _compute_crc32(filepath);
		snprintf(hash_out, hash_len, "%08x", crc);
		return 0;
	}
	case GEOSITE_DIFF_MD5:
		return _compute_md5(filepath, hash_out, hash_len);
	default:
		return -1;
	}
}

/* Extract domain and filename from URL for cache file naming.
 * URL: "https://domain.com/path/to/file.list"
 *   => domain = "domain.com", filename = "file.list"
 *   => cache = "domain.com-file.list" */
static void _extract_url_parts(const char *url, char *domain, size_t domain_len, char *filename, size_t filename_len)
{
	const char *p = url;

	/* Skip scheme */
	if (strncmp(p, "https://", 8) == 0) {
		p += 8;
	} else if (strncmp(p, "http://", 7) == 0) {
		p += 7;
	}

	/* Extract domain (up to first '/' or end) */
	const char *slash = strchr(p, '/');
	if (slash != NULL) {
		size_t dlen = (size_t)(slash - p);
		if (dlen >= domain_len) {
			dlen = domain_len - 1;
		}
		memcpy(domain, p, dlen);
		domain[dlen] = '\0';
	} else {
		safe_strncpy(domain, p, domain_len);
		filename[0] = '\0';
		return;
	}

	/* Extract filename from last '/' in full URL */
	const char *last_slash = strrchr(url, '/');
	if (last_slash != NULL && *(last_slash + 1) != '\0') {
		safe_strncpy(filename, last_slash + 1, filename_len);
	} else {
		safe_strncpy(filename, "index", filename_len);
	}
}

/* Extract set name from "/geosite-set:NAME/" or "/domain-set:NAME/" */
static inline const char *_geosite_extract_set_name(const char *domain)
{
	if (strncmp(domain, "domain-set:", sizeof("domain-set:") - 1) == 0) {
		return domain + sizeof("domain-set:") - 1;
	}
	if (strncmp(domain, "geosite-set:", sizeof("geosite-set:") - 1) == 0) {
		return domain + sizeof("geosite-set:") - 1;
	}
	return NULL;
}

/* Forward declaration */
static int _geosite_dat_update(struct geosite_dat *dat);

/* Domain cache management for reload diff */
static void _domain_cache_free(struct geosite_domain_cache *cache)
{
	if (cache->domains) {
		for (int i = 0; i < cache->count; i++) {
			free(cache->domains[i]);
		}
		free(cache->domains);
		cache->domains = NULL;
	}
	cache->count = 0;
}

#define DOMAIN_CACHE_CHUNK_SIZE 256

static int _domain_cache_collect(const char *domain, void *priv)
{
	struct geosite_domain_cache *cache = (struct geosite_domain_cache *)priv;
	if (cache->count >= GEOSITE_MAX_CACHED_DOMAINS) {
		return -1;
	}
	/* Expand in chunks to avoid per-entry realloc overhead */
	if ((cache->count % DOMAIN_CACHE_CHUNK_SIZE) == 0) {
		int new_capacity = cache->count + DOMAIN_CACHE_CHUNK_SIZE;
		if (new_capacity > GEOSITE_MAX_CACHED_DOMAINS) {
			new_capacity = GEOSITE_MAX_CACHED_DOMAINS;
		}
		char **new_ptr = realloc(cache->domains, (size_t)new_capacity * sizeof(char *));
		if (new_ptr == NULL) {
			return -1;
		}
		cache->domains = new_ptr;
	}
	cache->domains[cache->count] = strdup(domain);
	if (cache->domains[cache->count] == NULL) {
		return -1;
	}
	cache->count++;
	return 0;
}

/* Sorted caches make a diff O((N+M) log(N+M)), rather than quadratic. */
static int _domain_compare(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void _domain_cache_sort(struct geosite_domain_cache *cache)
{
	if (cache->count > 1) qsort(cache->domains, cache->count, sizeof(char *), _domain_compare);
}

static int _domain_cache_contains(const struct geosite_domain_cache *cache, const char *domain)
{
	return cache && cache->count && bsearch(&domain, cache->domains, cache->count,
		 sizeof(char *), _domain_compare) != NULL;
}

/* Walk directory components through held descriptors. No symlink, including
 * a parent symlink, may redirect a managed update. */
static int _geosite_parent_fd(const char *path, char *name, size_t size)
{
	char copy[DNS_MAX_PATH];
	if (!path || strlen(path) >= sizeof(copy)) return -1;
	safe_strncpy(copy, path, sizeof(copy));
	int dir = open(path[0] == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dir < 0) return -1;
	char *save = NULL, *part = strtok_r(copy, "/", &save);
	if (!part) { close(dir); return -1; }
	for (;;) {
		char *next = strtok_r(NULL, "/", &save);
		if (!strcmp(part, "..")) { close(dir); return -1; }
		if (!next) {
			if (!strcmp(part, ".") || strlen(part) >= size) { close(dir); return -1; }
			safe_strncpy(name, part, size);
			return dir;
		}
		int child = openat(dir, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		close(dir);
		if (child < 0) return -1;
		dir = child;
		part = next;
	}
}

static int _geosite_open_file_limit(const char *path, size_t limit)
{
	char name[DNS_MAX_PATH];
	int dir = _geosite_parent_fd(path, name, sizeof(name));
	if (dir < 0) return -1;
	int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	close(dir);
	struct stat st;
	if (fd >= 0 && (fstat(fd, &st) || !S_ISREG(st.st_mode) || (st.st_size < 0 || (uint64_t)st.st_size > limit))) {
		close(fd); fd = -1;
	}
	return fd;
}

static int _geosite_open_file(const char *path)
{
	return _geosite_open_file_limit(path, GEOSITE_MAX_FILE_SIZE);
}

void geosite_dat_table_init(void)
{
	hash_init(geosite_dat_table.dats);
#ifdef USE_CURL
	curl_global_init(CURL_GLOBAL_DEFAULT);
#endif
}

void geosite_set_table_init(void)
{
	hash_init(geosite_set_table.sets);
}

void geosite_dat_table_destroy(void)
{
	struct geosite_dat *dat = NULL;
	struct hlist_node *tmp = NULL;
	unsigned long i = 0;

	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
	{
		hlist_del_init(&dat->node);
		_domain_cache_free(&dat->old_domains);
		_domain_cache_free(&dat->new_domains);
		free(dat);
	}

#ifdef USE_CURL
	curl_global_cleanup();
#endif
}

void geosite_set_table_destroy(void)
{
	struct geosite_set *set = NULL;
	struct hlist_node *tmp = NULL;
	struct geosite_dat *dat_ref = NULL;
	struct geosite_dat *tmp_dat = NULL;
	unsigned long i = 0;

	hash_for_each_safe(geosite_set_table.sets, i, tmp, set, node)
	{
		hlist_del_init(&set->node);
		/* Free references in dat_list */
		list_for_each_entry_safe(dat_ref, tmp_dat, &set->dat_list, dat_list)
		{
			list_del(&dat_ref->dat_list);
			geosite_dat_put(dat_ref);
		}
		free(set);
	}
}

void geosite_log_config_summary(void)
{
	int dat_count = 0;
	int set_count = 0;
	int url_count = 0;
	struct geosite_dat *dat = NULL;
	unsigned long i;

	/* Count geosite-dat sources */
	hash_for_each(geosite_dat_table.dats, i, dat, node)
	{
		dat_count++;
		if (dat->is_url) {
			url_count++;
		}
	}

	/* Count geosite-set rules */
	struct geosite_set *set = NULL;
	hash_for_each(geosite_set_table.sets, i, set, node)
	{
		set_count++;
	}

	if (dat_count == 0 && set_count == 0) {
		return;
	}

	tlog(TLOG_NOTICE, "geosite MOD: %s", geosite_build_version());
	_geosite_log_lib_versions();

	tlog(TLOG_NOTICE,
		"geosite: %d dat source(s) (%d local, %d url), %d set rule(s), interval=%d, diff_algo=%s",
		dat_count, dat_count - url_count, url_count, set_count,
		geosite_updater.default_interval,
		geosite_updater.diff_algo == GEOSITE_DIFF_MTIME ? "mtime" : geosite_updater.diff_algo == GEOSITE_DIFF_CRC32 ? "crc32" : "md5");

	/* Log per-dat source status (cached/missing) */
	hash_for_each(geosite_dat_table.dats, i, dat, node)
	{
		if (dat->is_url) {
			if (access(dat->file, F_OK) == 0) {
				tlog(TLOG_NOTICE, "geosite-dat %s: cached (%s)", dat->name, dat->file);
			} else {
				tlog(TLOG_NOTICE, "geosite-dat %s: no cache, pending download from %s", dat->name, dat->url);
			}
		} else {
			tlog(TLOG_NOTICE, "geosite-dat %s: local (%s)", dat->name, dat->file);
		}
	}

	/* Warn if update-interval is too small relative to worst-case download time */
	int worst_case = geosite_updater.http_timeout * (geosite_updater.http_retry + 1) +
	                 geosite_updater.http_retry_interval * geosite_updater.http_retry;
	if (geosite_updater.default_interval > 0 && geosite_updater.default_interval < worst_case) {
		tlog(TLOG_WARN,
			"geosite: update-interval (%d) is less than worst-case download time (%d), "
			"consider increasing update-interval to avoid download overlap",
			geosite_updater.default_interval, worst_case);
	}
}

void geosite_save_domain_rule(const char *set_name, int argc, char *argv[])
{
	/* The same set may have distinct declarations in multiple rule groups. */
	struct geosite_domain_rule_entry *entry = zalloc(1, sizeof(*entry));
	if (entry == NULL) {
		tlog(TLOG_ERROR, "geosite: failed to save domain rule for %s", set_name);
		return;
	}

	safe_strncpy(entry->set_name, set_name, DNS_MAX_CNAME_LEN);

	/* Track the current rule group where the rule will be stored.
	 * This is determined by the -g option (if present) or the current group
	 * at the time of parsing. During reload, we use this to ensure rules
	 * are deleted and re-added to the same group. */
	struct dns_conf_group *current_group = _config_current_rule_group();
	if (current_group != NULL) {
		safe_strncpy(entry->rule_group, current_group->group_name, sizeof(entry->rule_group));
	}

	entry->argc = argc;
	entry->argv = zalloc(argc, sizeof(char *));
	if (entry->argv == NULL) {
		free(entry);
		tlog(TLOG_ERROR, "geosite: failed to save domain rule argv for %s", set_name);
		return;
	}
	for (int i = 0; i < argc; i++) {
		entry->argv[i] = strdup(argv[i]);
		if (entry->argv[i] == NULL) {
			for (int j = 0; j < i; j++) {
				free(entry->argv[j]);
			}
			free(entry->argv);
			free(entry);
			tlog(TLOG_ERROR, "geosite: failed to save domain rule argv for %s", set_name);
			return;
		}
	}

	list_add_tail(&entry->list, &geosite_domain_rule_list);
	tlog(TLOG_DEBUG, "geosite: saved domain rule for set '%s' (argc=%d, group=%s)", set_name, argc,
		 entry->rule_group[0] ? entry->rule_group : "(default)");
}

struct geosite_dat *geosite_dat_get(const char *name)
{
	uint32_t key = hash_string(name);
	struct geosite_dat *dat = NULL;

	hash_for_each_possible(geosite_dat_table.dats, dat, node, key)
	{
		if (strcmp(dat->name, name) == 0) {
			atomic_inc(&dat->refcnt);
			return dat;
		}
	}

	return NULL;
}

/* Find geosite_dat by name in hash table without incrementing refcnt.
 * Used internally for field updates (e.g., downloading thread updating flags).
 * Caller must hold appropriate synchronization. */
static struct geosite_dat *_geosite_dat_find_by_name(const char *name)
{
	uint32_t key = hash_string(name);
	struct geosite_dat *dat = NULL;

	hash_for_each_possible(geosite_dat_table.dats, dat, node, key)
	{
		if (strcmp(dat->name, name) == 0) {
			return dat;
		}
	}

	return NULL;
}

void geosite_dat_put(struct geosite_dat *dat)
{
	if (dat == NULL) {
		return;
	}
	if (atomic_dec_and_test(&dat->refcnt)) {
		tlog(TLOG_WARN, "geosite-dat %s: refcnt reached zero (potential reference counting bug)", dat->name);
	}
}

/* Check if a string looks like a URL */
static int _is_url(const char *str)
{
	if (str == NULL) {
		return 0;
	}
	return (strncmp(str, "http://", 7) == 0 || strncmp(str, "https://", 8) == 0);
}

#ifdef USE_CURL
/* libcurl write callback: append data to FILE* */
static size_t _curl_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata)
{
	FILE *fp = userdata;
	if (size && nmemb > SIZE_MAX / size) return 0;
	size_t bytes = size * nmemb;
	long position = ftell(fp);
	size_t limit = binary_transfer ? GEOSITE_DB_MAX_FILE_SIZE : GEOSITE_MAX_FILE_SIZE;
	if (position < 0 || bytes > limit || (size_t)position > limit - bytes)
		return 0;
	return fwrite(ptr, 1, bytes, fp);
}

/* libcurl header callback: capture ETag from response headers */
struct _curl_header_data {
	char etag[128];
	int http_code;
};

static size_t _curl_header_cb(char *buffer, size_t size, size_t nitems, void *userdata)
{
	struct _curl_header_data *hd = (struct _curl_header_data *)userdata;
	size_t total = size * nitems;

	/* Capture HTTP status code */
	if (strncasecmp(buffer, "HTTP/", 5) == 0) {
		char *code_start = buffer + 9; /* skip "HTTP/x.x " */
		if (*code_start) {
			hd->http_code = atoi(code_start);
		}
		return total;
	}

	/* Capture ETag header */
	if (strncasecmp(buffer, "etag:", 5) == 0) {
		const char *val = buffer + 5;
		while (*val == ' ' || *val == '\t') val++;
		size_t vlen = total - (size_t)(val - buffer);
		/* Strip trailing \r\n */
		while (vlen > 0 && (val[vlen - 1] == '\r' || val[vlen - 1] == '\n')) {
			vlen--;
		}
		if (vlen >= sizeof(hd->etag)) {
			vlen = sizeof(hd->etag) - 1;
		}
		memcpy(hd->etag, val, vlen);
		hd->etag[vlen] = '\0';
	}

	return total;
}

/*
 * Download file from URL using libcurl.
 * Returns: 0 = success (file changed), 1 = not modified (304), -1 = error.
 * If etag_out is non-NULL, stores the new ETag on success.
 */
static int _download_file(const char *url, const char *output_path, const char *etag_in, char *etag_out)
{
	CURL *curl = NULL;
	CURLcode res;
	FILE *fp = NULL;
	long http_code = 0;
	char errbuf[CURL_ERROR_SIZE] = {0};
	char dir[PATH_MAX] = {0};
	int ret = -1;
	struct curl_slist *headers = NULL;
	struct _curl_header_data header_data = {.http_code = 0};

	/* Ensure output directory exists */
	strncpy(dir, output_path, sizeof(dir) - 1);
	char *last_slash = strrchr(dir, '/');
	if (last_slash != NULL) {
		*last_slash = '\0';
		if (access(dir, F_OK) != 0) {
			char mkdir_cmd[PATH_MAX + 32];
			snprintf(mkdir_cmd, sizeof(mkdir_cmd), "mkdir -p '%s'", dir);
			if (system(mkdir_cmd) != 0) {
				/* ignore mkdir failure, curl will report error if dir doesn't exist */
			}
		}
	}

	curl = curl_easy_init();
	if (curl == NULL) {
		tlog(TLOG_ERROR, "geosite: curl_easy_init failed");
		return -1;
	}

	int output_fd = open(output_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	fp = output_fd < 0 ? NULL : fdopen(output_fd, "wb");
	if (output_fd >= 0 && fp == NULL) close(output_fd);
	if (fp == NULL) {
		tlog(TLOG_ERROR, "geosite: failed to create file %s: %s", output_path, strerror(errno));
		curl_easy_cleanup(curl);
		return -1;
	}

	if (binary_transfer) {
		curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, binary_db_progress);
		curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	}
	curl_easy_setopt(curl, CURLOPT_URL, url);
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, _curl_write_cb);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
	curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, _curl_header_cb);
	curl_easy_setopt(curl, CURLOPT_HEADERDATA, &header_data);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
	curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE,
					 (curl_off_t)(binary_transfer ? GEOSITE_DB_MAX_FILE_SIZE : GEOSITE_MAX_FILE_SIZE));
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (long)geosite_updater.http_timeout > 30 ? 30L : (long)geosite_updater.http_timeout);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)geosite_updater.http_timeout);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, geosite_updater.user_agent);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_FAILONERROR, 0L);
	curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);

	/* If ETag is provided and enabled, add If-None-Match header */
	if (geosite_updater.use_etag && etag_in && etag_in[0] != '\0') {
		char if_none_match[256];
		snprintf(if_none_match, sizeof(if_none_match), "If-None-Match: %s", etag_in);
		headers = curl_slist_append(headers, if_none_match);
		curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	}

	tlog(TLOG_DEBUG, "geosite: downloading %s", url);
	res = curl_easy_perform(curl);

	if (res == CURLE_OK) {
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
		if (http_code == 304) {
			/* Not Modified — caller will log with diff-algo info */
			fclose(fp);
			unlink(output_path);
			curl_easy_cleanup(curl);
			if (headers) curl_slist_free_all(headers);
			/* Still update etag_out with the returned ETag if any */
			if (etag_out && header_data.etag[0]) {
				safe_strncpy(etag_out, header_data.etag, 128);
			}
			return 1;
		}
		if (http_code == 200) {
			ret = 0;
		} else {
			tlog(TLOG_ERROR, "geosite: download %s returned HTTP %ld", url, http_code);
		}
	} else {
		tlog(TLOG_ERROR, "geosite: download %s failed: %s", url, errbuf[0] ? errbuf : curl_easy_strerror(res));
	}

	if (ferror(fp) || fflush(fp) || fsync(fileno(fp))) ret = -1;
	if (fclose(fp)) ret = -1;
	curl_easy_cleanup(curl);
	if (headers) curl_slist_free_all(headers);

	/* Store the new ETag */
	if (ret == 0 && etag_out && header_data.etag[0]) {
		safe_strncpy(etag_out, header_data.etag, 128);
	}

	if (ret != 0) {
		unlink(output_path);
	}

	return ret;
}
#else
/* Download file from URL using wget or curl (fallback) */
static int _download_file(const char *url, const char *output_path, const char *etag_in, char *etag_out)
{
	char cmd[PATH_MAX * 2 + 128];
	int ret;
	(void)etag_in;
	(void)etag_out;

	/* Try wget first, suppress stderr to avoid "not found" pollution */
	if (geosite_updater.user_agent[0]) {
		ret = snprintf(cmd, sizeof(cmd),
			"{ wget -q --timeout=%d --user-agent='%s' -O \"%s\" \"%s\" 2>/dev/null || "
			"curl -sL --connect-timeout %d -m %d -A '%s' -o \"%s\" \"%s\" 2>/dev/null; }",
			geosite_updater.http_timeout, geosite_updater.user_agent, output_path, url,
			geosite_updater.http_timeout > 30 ? 30 : geosite_updater.http_timeout,
			geosite_updater.http_timeout, geosite_updater.user_agent, output_path, url);
	} else {
		ret = snprintf(cmd, sizeof(cmd),
			"{ wget -q --timeout=%d -O \"%s\" \"%s\" 2>/dev/null || "
			"curl -sL --connect-timeout %d -m %d -o \"%s\" \"%s\" 2>/dev/null; }",
			geosite_updater.http_timeout, output_path, url,
			geosite_updater.http_timeout > 30 ? 30 : geosite_updater.http_timeout,
			geosite_updater.http_timeout, output_path, url);
	}
	if (ret < 0 || ret >= (int)sizeof(cmd)) {
		tlog(TLOG_ERROR, "command too long for URL: %s", url);
		return -1;
	}

	tlog(TLOG_DEBUG, "geosite: downloading %s (wget/curl fallback)", url);
	ret = system(cmd);
	if (ret != 0) {
		tlog(TLOG_ERROR, "geosite: download %s failed (wget/curl not available or network error)", url);
		return -1;
	}

	return 0;
}
#endif /* USE_CURL */

/* Check if a domain string (already punycode-encoded) is valid for geosite rules.
 * Allows: alphanumeric, hyphen, dot, wildcard (*), and include (+).
 * Rejects: IP addresses, empty strings, overly long labels, etc.
 * On failure, *reason describes the specific rule that was violated. */
static int _is_valid_domain_reason(const char *domain, const char **reason)
{
	*reason = NULL;
	if (domain == NULL || domain[0] == '\0') {
		*reason = "empty domain";
		return 0;
	}

	size_t len = strlen(domain);
	if (len > DNS_MAX_CNAME_LEN - 1) {
		*reason = "domain exceeds maximum length";
		return 0;
	}

	/* Reject pure numeric strings that look like IP addresses */
	int has_alpha = 0;
	int has_dot = 0;
	int label_len = 0;

	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)domain[i];

		if (c >= 'a' && c <= 'z') {
			has_alpha = 1;
			label_len++;
			continue;
		}
		if (c >= '0' && c <= '9') {
			label_len++;
			continue;
		}
		if (c == '-') {
			/* Hyphen cannot be at start or end of a label */
			if (label_len == 0 || (i + 1 < len && domain[i + 1] == '.')) {
				*reason = "hyphen at start or end of a label";
				return 0;
			}
			label_len++;
			continue;
		}
		if (c == '.') {
			if (label_len == 0) {
				/* Allow leading dot after '+' prefix (e.g., "+.example.com") */
				if (i == 1 && domain[0] == '+') {
					label_len = 0;
					has_dot = 1;
					continue;
				}
				/* Consecutive dots or leading dot after normalization */
				*reason = "consecutive or leading dot";
				return 0;
			}
			if (label_len > 63) {
				/* Label too long (RFC 1035) */
				*reason = "label exceeds 63-byte limit";
				return 0;
			}
			has_dot = 1;
			label_len = 0;
			continue;
		}
		if (c == '*') {
			/* Wildcard: must be the only char or followed by a dot (e.g., "*.example.com") */
			if (i == 0 && (len == 1 || domain[1] == '.')) {
				continue;
			}
			*reason = "wildcard '*' only allowed as a leading label";
			return 0;
		}
		if (c == '+') {
			/* Include marker: must be the first char (e.g., "+example.com", "+.example.com") */
			if (i == 0) {
				continue;
			}
			*reason = "include marker '+' only allowed at start";
			return 0;
		}
		/* Reject any other character (punycode xn-- prefix is allowed since it's alphanumeric + '-') */
		*reason = "invalid character in domain";
		return 0;
	}

	/* Final label length check */
	if (label_len > 63 || label_len == 0) {
		*reason = label_len == 0 ? "empty trailing label" : "label exceeds 63-byte limit";
		return 0;
	}

	/* Reject if it looks like an IPv4 address (e.g., "1.2.3.4" with no alpha) */
	if (!has_alpha && has_dot) {
		/* Count dots — IPv4 has exactly 3 */
		int dots = 0;
		for (size_t i = 0; i < len; i++) {
			if (domain[i] == '.') {
				dots++;
			}
		}
		if (dots == 3) {
			*reason = "IPv4 address is not a domain";
			return 0;
		}
	}

	return 1;
}

/* Parse a geosite list file and call callback for each domain */
/* One strict parser for validation, downloading and rule construction.
 * No silent dropping of invalid/truncated lines or callback failures. */
static int _parse_geosite_file(const char *file, geosite_domain_cb callback, void *priv)
{
	int fd = _geosite_open_file(file);
	if (fd < 0) return -1;
	FILE *fp = fdopen(fd, "r");
	if (!fp) { close(fd); return -1; }
	char *line = NULL;
	size_t capacity = 0, total = 0;
	ssize_t len;
	const char *reason = NULL;
	int ret = 0, line_no = 0;
	while ((len = getline(&line, &capacity, fp)) >= 0) {
		line_no++;
		total += len;
		if (len >= MAX_LINE_LEN) { reason = "line length reaches 4096-byte limit"; ret = -1; break; }
		if (total > GEOSITE_MAX_FILE_SIZE) { reason = "file exceeds 64 MiB limit"; ret = -1; break; }
		if (memchr(line, 0, len)) { reason = "NUL byte in line"; ret = -1; break; }
		char *p = line;
		if (line_no == 1 && len >= 3 && !memcmp(p, "\xef\xbb\xbf", 3)) p += 3;
		while (isspace((unsigned char)*p)) p++;
		if (!*p || *p == '#') continue;
		char *end = p;
		while (*end && !isspace((unsigned char)*end)) end++;
		char *tail = end;
		if (*end) *tail++ = 0;
		while (isspace((unsigned char)*tail)) tail++;
		if (*tail && *tail != '#') { reason = "unexpected trailing text after domain"; ret = -1; break; }
		while (*p == '.') p++;
		char domain[DNS_MAX_CNAME_LEN];
		if (strlen(p) >= sizeof(domain)) { reason = "domain exceeds maximum length"; ret = -1; break; }
		if (utf8_to_punycode(p, strlen(p), domain, sizeof(domain)) <= 0) {
			reason = "invalid UTF-8 or IDN domain"; ret = -1; break;
		}
		if (!_is_valid_domain_reason(domain, &reason)) { ret = -1; break; }
		if (callback(domain, priv) != 0) {
			reason = "domain count limit exceeded or callback failed"; ret = -1; break;
		}
	}
	if (ferror(fp)) { ret = -1; reason = "file read error"; }
	if (ret) {
		const char *dat_name = geosite_candidate_dat ? geosite_candidate_dat->name : geosite_validating_name;
		if (dat_name) {
			tlog(TLOG_ERROR, "geosite: invalid candidate for '%s' (%s) near line %d: %s",
			     dat_name, file, line_no, reason ? reason : "unknown reason");
		} else {
			tlog(TLOG_ERROR, "geosite: invalid candidate %s near line %d: %s",
			     file, line_no, reason ? reason : "unknown reason");
		}
		_geosite_set_error("invalid_content: line %d: %s", line_no, reason ? reason : "unknown reason");
	}
	free(line);
	if (fclose(fp)) ret = -1;
	return ret;
}

static int _geosite_count(const char *domain, void *priv)
{
	int *count = priv;
	(void)domain;
	return ++*count > GEOSITE_MAX_CACHED_DOMAINS ? -1 : 0;
}

int geosite_validate_file(const char *path, int allow_empty)
{
	int count = 0;
	return _parse_geosite_file(path, _geosite_count, &count) == 0 && (allow_empty || count > 0) ? 0 : -1;
}

/* Publish only after the candidate rule trees have been built successfully. */
static int _geosite_publish_file(struct geosite_dat *dat, const char *candidate, int legacy_error)
{
	char target[DNS_MAX_PATH], source[DNS_MAX_PATH];
	int dir = _geosite_parent_fd(dat->file, target, sizeof(target));
	int staged_dir = _geosite_parent_fd(candidate, source, sizeof(source));
	if (dir < 0 || staged_dir < 0) { if (dir >= 0) close(dir); if (staged_dir >= 0) close(staged_dir); return -1; }
	struct stat previous, staged, directory;
	if (fstat(dir, &directory) || (directory.st_mode & 0022)) {
        if (legacy_error) _geosite_set_error("publish: directory is group/world writable or inaccessible");
        else tlog(TLOG_ERROR, "geosite-db publish: directory is group/world writable or inaccessible");
		close(dir); close(staged_dir); return -1;
	}
	int have_old = fstatat(dir, target, &previous, AT_SYMLINK_NOFOLLOW) == 0;
	int fd = openat(staged_dir, source, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	int ret = -1;
	if (fd < 0 || fstat(fd, &staged) || !S_ISREG(staged.st_mode)) goto out;
	if (have_old && !S_ISREG(previous.st_mode)) goto out;
	if (have_old && ((staged.st_uid != previous.st_uid || staged.st_gid != previous.st_gid) &&
		fchown(fd, previous.st_uid, previous.st_gid))) goto out;
	if (fchmod(fd, have_old ? previous.st_mode & 0777 : 0600) || fsync(fd)) goto out;
	if (renameat(staged_dir, source, dir, target)) goto out;
	/* Publication succeeded. A durability warning must not pretend it rolled back. */
	if (fsync(dir)) tlog(TLOG_WARN, "geosite saved, directory sync failed: %s", strerror(errno));
	ret = 0;
 out:
	if (ret) {
		int saved_errno = errno;
        if (legacy_error) _geosite_set_error("publish: cannot replace file: %s", strerror(saved_errno));
        else tlog(TLOG_ERROR, "geosite-db publish: cannot replace file: %s", strerror(saved_errno));
	}
	if (fd >= 0) close(fd);
	close(dir); close(staged_dir);
	return ret;
}

static int _geosite_publish_candidate(void)
{
	return geosite_candidate_dat ? _geosite_publish_file(geosite_candidate_dat, geosite_candidate_path, 1) : 0;
}

#ifdef __linux__
/* eventfd management for async download notifications */
int geosite_get_download_event_fd(void)
{
	return geosite_download_efd;
}

int geosite_download_event_init(void)
{
	if (geosite_download_efd >= 0) {
		return 0;
	}
	geosite_main_thread = pthread_self();
	geosite_download_efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (geosite_download_efd < 0) {
		tlog(TLOG_ERROR, "geosite: create download eventfd failed, %s", strerror(errno));
		return -1;
	}
	geosite_main_ready = 1;
	return 0;
}

void geosite_download_event_destroy(void)
{
	_geosite_cancel_jobs();
	if (geosite_download_efd >= 0) {
		close(geosite_download_efd);
		geosite_download_efd = -1;
	}
}

/* Notify main thread that download is complete */
static void _geosite_notify_download_complete(void)
{
	if (geosite_download_efd < 0) {
		return;
	}
	uint64_t val = 1;
	int unused __attribute__((unused));
	unused = write(geosite_download_efd, &val, sizeof(val));
}
#endif /* __linux__ */

#ifndef __linux__
/* Stubs for non-Linux platforms (no async download, use sync fallback) */
int geosite_get_download_event_fd(void) { return -1; }
int geosite_download_event_init(void) { return 0; }
void geosite_download_event_destroy(void) {}
#endif
struct geosite_download_arg {
	char name[DNS_MAX_CNAME_LEN];
	char url[DNS_MAX_PATH];
	char file[DNS_MAX_PATH];
	char etag[128];                     /* current ETag for conditional download */
	enum geosite_diff_algo diff_algo;   /* algorithm for content comparison */
	int is_url;
};

/* Download and normalize a single URL geosite-dat.
 *
 * Common core used by both:
 *   - _geosite_download_thread()  [async background]
 *   - geosite_download_url_files_sync()  [synchronous for --check-domain-rule]
 *
 * Parameters:
 *   dat       - geosite_dat to download (must be is_url==1)
 *   out_etag  - [out] new ETag from server response (128 bytes)
 *
 * Returns:
 *    0 = success (file downloaded, normalized, renamed)
 *    1 = not modified (304 Not Modified)
 *   -1 = error (download failed or normalize failed)
 */
static int _geosite_download_one_url(struct geosite_dat *dat, char *out_etag)
{
	int generation = atomic32_read(&dat->generation);
	int ret = -1;
	char temp_file[DNS_MAX_PATH], workspace[DNS_MAX_PATH];
	const char *tmpdir = getenv("TMPDIR");
	if (!tmpdir || !*tmpdir) tmpdir = "/tmp";
	if (snprintf(workspace, sizeof(workspace), "%s/smartdns-geosite.XXXXXX", tmpdir) >= (int)sizeof(workspace) || !mkdtemp(workspace)) return -1;
	if (snprintf(temp_file, sizeof(temp_file), "%s/input", workspace) >= (int)sizeof(temp_file)) { rmdir(workspace); return -1; }
	int fd = open(temp_file, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) { rmdir(workspace); return -1; }
	close(fd);

	/* Download with ETag support, retry on failure */
	int retry = 0;
	for (retry = 0; retry <= geosite_updater.http_retry; retry++) {
		ret = _download_file(dat->url, temp_file, dat->etag, out_etag);
		if (ret >= 0 || retry >= geosite_updater.http_retry) {
			break;
		}
		tlog(TLOG_WARN, "geosite-dat %s: download failed, retry %d/%d",
			 dat->name, retry + 1, geosite_updater.http_retry);
		sleep(geosite_updater.http_retry_interval);
	}

	if (ret == 1) {
		unlink(temp_file);
		rmdir(workspace);
		const char *algo_name = (geosite_updater.diff_algo == GEOSITE_DIFF_CRC32) ? "crc32" :
		                        (geosite_updater.diff_algo == GEOSITE_DIFF_MD5)   ? "md5" : "mtime";
		tlog(TLOG_DEBUG, "geosite-dat %s: content not changed (ETag 304, skipped %s check)",
			 dat->name, algo_name);
		return 1; /* 304 Not Modified */
	}
	if (ret != 0) {
		_geosite_set_error("download: HTTP or network failure for '%s' after %d attempts",
		                   dat->name, geosite_updater.http_retry + 1);
		unlink(temp_file);
		rmdir(workspace);
		return -1; /* download failed */
	}

	/* Parse before publication. Keep the original response bytes; normalization
	 * happens in the shared parser and its retained domain cache. */
	if (geosite_validate_file(temp_file, 0)) {
		_geosite_set_error_default("invalid_content: empty or invalid downloaded candidate for '%s'", dat->name);
		unlink(temp_file); rmdir(workspace); return -1;
	}
	char target_name[DNS_MAX_PATH], parent[DNS_MAX_PATH], candidate[DNS_MAX_PATH + 32];
	int parent_fd = _geosite_parent_fd(dat->file, target_name, sizeof(target_name));
	if (parent_fd < 0) {
		_geosite_set_error("publish: cannot open target directory for '%s'", dat->name);
		unlink(temp_file); rmdir(workspace); return -1;
	}
	close(parent_fd);
	safe_strncpy(parent, dat->file, sizeof(parent));
	char *slash = strrchr(parent, '/');
	if (slash) { if (slash == parent) slash[1] = 0; else *slash = 0; } else safe_strncpy(parent, ".", sizeof(parent));
	if (snprintf(candidate, sizeof(candidate), "%s/.geosite-XXXXXX", parent) >= (int)sizeof(candidate)) {
		_geosite_set_error("publish: candidate path too long for '%s'", dat->name);
		unlink(temp_file); rmdir(workspace); return -1;
	}
	int output = mkstemp(candidate);
	int input = _geosite_open_file(temp_file);
	ret = -1;
	if (output >= 0 && input >= 0) {
		char buffer[8192]; ssize_t n;
		ret = 0;
		while ((n = read(input, buffer, sizeof(buffer))) > 0) {
			ssize_t pos = 0;
			while (pos < n) { ssize_t written = write(output, buffer + pos, n - pos); if (written <= 0) { ret = -1; break; } pos += written; }
			if (ret) break;
		}
		if (n < 0 || fsync(output)) ret = -1;
	}
	if (input >= 0) close(input);
	if (output >= 0 && close(output)) ret = -1;
	if (!ret) ret = _geosite_request_commit(dat->name, candidate, 0, generation);
	if (ret) _geosite_set_error_default("commit: candidate rejected for '%s'", dat->name);
	unlink(candidate); unlink(temp_file); rmdir(workspace);
	return ret;
}

#ifdef __linux__
/* Background download thread function — wraps _geosite_download_one_url() */
static void *_geosite_download_thread(void *arg)
{
	struct geosite_download_arg *dlarg = (struct geosite_download_arg *)arg;
	int ret = -1;
	char new_etag[128] = {0};

	if (dlarg->is_url) {
		struct geosite_dat *dat = _geosite_dat_find_by_name(dlarg->name);
		if (dat == NULL) {
			tlog(TLOG_ERROR, "geosite-dat %s: not found in table", dlarg->name);
			goto out;
		}

		ret = _geosite_download_one_url(dat, new_etag);

		if (ret == 1) {
			/* 304 Not Modified */
			dat->last_update = time(NULL);
			dat->downloading = 0;
			if (new_etag[0]) {
				safe_strncpy(dat->etag, new_etag, sizeof(dat->etag));
			}
			goto out_skip_notify;
		}

		if (ret != 0) {
			goto out;
		}

		/* Update ETag on success */
		if (new_etag[0]) {
			safe_strncpy(dat->etag, new_etag, sizeof(dat->etag));
		}
	}

out:
	/* Finalize download state. Only a successful download marks the dat as
	 * needing update — marking failures too made the reload machinery clear
	 * the flag and reset last_update, which postponed the next retry until
	 * the full interval had elapsed (e.g. a failed first download at startup
	 * would not be retried for hours). On failure, downloading is simply
	 * cleared so the periodic check retries on the next tick. */
	if (dlarg->is_url) {
		struct geosite_dat *dat = _geosite_dat_find_by_name(dlarg->name);
		if (dat) {
			dat->downloading = 0;
			if (ret == 0) {
				dat->need_update = 1;
			}
		}
	}

	if (ret == 0) {
		tlog(TLOG_INFO, "geosite-dat %s: download successful, content updated", dlarg->name);
	} else {
		tlog(TLOG_ERROR, "geosite-dat %s: download failed", dlarg->name);
	}
	free(arg);
	_geosite_notify_download_complete();
	return NULL;

out_skip_notify:
	/* 304 fast path: downloading already cleared, no need to notify main thread */
	free(arg);
	return NULL;
}
#endif /* __linux__ */

static int _geosite_dat_update(struct geosite_dat *dat)
{
	if (!dat->is_url) {
		/* For local files, detect changes based on configured diff-algo */
		struct stat st;
		if (stat(dat->file, &st) != 0) {
			tlog(TLOG_WARN, "geosite-dat %s: cannot stat file %s", dat->name, dat->file);
			return -1;
		}

		switch (geosite_updater.diff_algo) {
		case GEOSITE_DIFF_MTIME:
			/* Compare mtime (original behavior) */
			if ((unsigned int)st.st_mtime == dat->last_update) {
				return -1;
			}
			tlog(TLOG_DEBUG, "geosite-dat %s: file changed (old_mtime=%u, new_mtime=%u)",
				 dat->name, dat->last_update, (unsigned int)st.st_mtime);
			dat->last_update = st.st_mtime;
			break;

		case GEOSITE_DIFF_CRC32:
		case GEOSITE_DIFF_MD5: {
			/* Fast path: skip hashing when mtime is unchanged since the
			 * last hash computation (last_update stores the mtime baseline
			 * for local files). */
			if (dat->file_hash[0] != '\0' && (unsigned int)st.st_mtime == dat->last_update) {
				return -1;
			}

			/* Compute hash and compare with stored hash */
			char new_hash[33] = {0};
			if (_compute_file_hash(dat->file, geosite_updater.diff_algo, new_hash, sizeof(new_hash)) != 0) {
				tlog(TLOG_WARN, "geosite-dat %s: failed to compute file hash", dat->name);
				return -1;
			}
			if (dat->file_hash[0] != '\0' && strcmp(new_hash, dat->file_hash) == 0) {
				/* Hash unchanged — refresh mtime baseline to keep the fast path effective */
				dat->last_update = st.st_mtime;
				return -1;
			}
			tlog(TLOG_DEBUG, "geosite-dat %s: file changed (old_hash=%s, new_hash=%s)",
				 dat->name, dat->file_hash[0] ? dat->file_hash : "(none)", new_hash);
			safe_strncpy(dat->file_hash, new_hash, sizeof(dat->file_hash));
			dat->last_update = st.st_mtime;
			break;
		}
		default:
			return -1;
		}

		/*
		 * For local files, the file has already been modified externally.
		 * old_domains was cached at registration time (or after the previous
		 * reload), so it holds the PREVIOUS file content for diff-based rule
		 * removal. Do NOT overwrite old_domains here.
		 */
		return 0;
	}

	/* URL sources: handled by async download in geosite_check_and_download() */
	return -1;
}

/* Synchronously download all URL-based geosite-dat files and check local files.
 * Blocks until all downloads complete and rules are reloaded.
 * Used by --check-domain-rule to ensure latest data before checking.
 *
 * Reuses:
 *   - _geosite_download_one_url()  for URL sources (download+normalize)
 *   - _geosite_dat_update()        for local file change detection (mtime/hash) */
static int _geosite_reload_rules_internal(int skip_mtime_check);

/* Progress lines for the synchronous path are opt-in: the caller (the
 * --check-domain-rule CLI) enables them so a slow download is visible instead
 * of looking like a hang, while the daemon and plugin paths stay silent. */
static int _geosite_sync_progress = 0;

void geosite_sync_set_progress(int enable)
{
	_geosite_sync_progress = enable;
}

static void _geosite_sync_print(const char *fmt, ...)
{
	va_list ap;

	if (!_geosite_sync_progress) {
		return;
	}
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fflush(stdout);
}

static int _geosite_download_url_files_sync(int force)
{
	int failed = 0;
	struct geosite_dat *dat = NULL;
	unsigned long i = 0;

	hash_for_each(geosite_dat_table.dats, i, dat, node)
	{
		if (dat->is_url) {
			/* A cached copy is what the rule match would load anyway, so do
			 * not go to the network when one exists. Otherwise an
			 * unreachable source costs http-timeout * (retry + 1) seconds
			 * (300s x 3 by default) before anything else happens. */
			if (!force && access(dat->file, F_OK) == 0) {
				_geosite_sync_print("  %s: cached, skip download (%s)\n", dat->name, dat->file);
				continue;
			}

			/* URL source: download + normalize */
			_geosite_sync_print("  %s: downloading %s ...\n", dat->name, dat->url);
			tlog(TLOG_INFO, "geosite: sync downloading %s from %s...", dat->name, dat->url);
			char new_etag[128] = {0};
			int dl_ret = _geosite_download_one_url(dat, new_etag);

			if (dl_ret == 1) {
				/* 304 Not Modified */
				dat->last_update = time(NULL);
				if (new_etag[0]) {
					safe_strncpy(dat->etag, new_etag, sizeof(dat->etag));
				}
				_geosite_sync_print("  %s: not modified\n", dat->name);
				continue;
			}

			if (dl_ret != 0) {
				tlog(TLOG_ERROR, "geosite-dat %s: sync download failed after %d retries", dat->name,
					 geosite_updater.http_retry + 1);
				_geosite_sync_print("  %s: download failed\n", dat->name);
				failed = 1;
				continue;
			}

			/* Download succeeded — update ETag and mark for reload */
			if (new_etag[0]) {
				safe_strncpy(dat->etag, new_etag, sizeof(dat->etag));
			}

			dat->need_update = 1;
			dat->last_update = time(NULL);

			_geosite_sync_print("  %s: downloaded\n", dat->name);
			tlog(TLOG_INFO, "geosite-dat %s: sync download complete, file updated", dat->name);
		} else {
			/* Local file: check for changes using configured diff-algo (mtime/crc32/md5) */
			if (_geosite_dat_update(dat) == 0) {
				dat->need_update = 1;
				tlog(TLOG_DEBUG, "geosite-dat %s: local file changed", dat->name);
			}
		}
	}

	/* Reload rules if any files were updated */
	int reload_result = geosite_reload_rules();
	return failed ? -1 : reload_result;
}

/* Download URL sources that have no cached file yet; cached sources are used
 * as-is, no network access. */
int geosite_download_url_files_sync(void)
{
	return _geosite_download_url_files_sync(0);
}

/* Force a full re-download of every URL source, cached or not. */
int geosite_download_url_files_sync_force(void)
{
	struct geosite_dat *dat = NULL;
	unsigned long i = 0;

	/* Clear ETags on all URL sources to bypass conditional download */
	hash_for_each(geosite_dat_table.dats, i, dat, node)
	{
		if (dat->is_url) {
			dat->etag[0] = '\0';
		}
	}

	return _geosite_download_url_files_sync(1);
}

/* Synchronously download a single URL-based geosite-dat file by name.
 * If force is non-zero, clears the ETag for that entry first.
 * Returns 0 on success, -1 if not found or not a URL source, or download error. */
int geosite_download_single_url_file_sync(const char *name, int force)
{
	_geosite_error_reset();
	struct geosite_dat *dat = _geosite_dat_find_by_name(name);

	if (dat == NULL) {
		tlog(TLOG_ERROR, "geosite-dat '%s': not found in config", name);
		_geosite_set_error("not_found: geosite dat '%s' not found in config", name);
		return -1;
	}

	if (!dat->is_url) {
		tlog(TLOG_ERROR, "geosite-dat '%s': is a local file, cannot download", name);
		_geosite_set_error("invalid_request: geosite '%s' is a local file, cannot download", name);
		return -1;
	}

	if (force) {
		dat->etag[0] = '\0';
	}

	tlog(TLOG_INFO, "geosite: sync downloading %s from %s...", dat->name, dat->url);
	char new_etag[128] = {0};
	int dl_ret = _geosite_download_one_url(dat, new_etag);

	if (dl_ret == 1) {
		/* 304 Not Modified */
		dat->last_update = time(NULL);
		if (new_etag[0]) {
			safe_strncpy(dat->etag, new_etag, sizeof(dat->etag));
		}
		tlog(TLOG_INFO, "geosite-dat %s: not modified (304)", dat->name);
		return 0;
	}

	if (dl_ret != 0) {
		tlog(TLOG_ERROR, "geosite-dat %s: sync download failed after %d retries", dat->name,
			 geosite_updater.http_retry + 1);
		_geosite_set_error_default("download: sync download failed for '%s'", dat->name);
		return -1;
	}

	/* Download succeeded — update ETag and mark for reload */
	if (new_etag[0]) {
		safe_strncpy(dat->etag, new_etag, sizeof(dat->etag));
	}

	dat->need_update = 1;
	dat->last_update = time(NULL);
	tlog(TLOG_INFO, "geosite-dat %s: sync download complete, file updated", dat->name);

	/* Reload rules (skip mtime re-check, download already confirmed) */
	return geosite_reload_rules();
}

/* Check geosite data sources for updates.
 * Called every 5 seconds from the DNS server main loop.
 * The check frequency is governed by each dat's update_interval (default from
 * geosite-updater); users who want faster refresh can lower it.
 *   - URL sources: submits async download tasks (non-blocking); rule reload
 *     happens via eventfd notification when a download completes.
 *   - Local files: cheap stat/hash change detection; reload runs synchronously
 *     here when a change is detected.
 * dat->last_check is the interval gate timestamp. dat->last_update keeps its
 * role as the mtime/hash change-detection baseline for local files and the
 * last-download time for URL sources — it must never be overwritten with
 * wall-clock time for local files. */
int geosite_check_and_download(void)
{
	geosite_db_tick();
	struct geosite_dat *dat = NULL;
	struct hlist_node *tmp = NULL;
	unsigned long i = 0;
	unsigned int now = time(NULL);
	int has_local_update = 0;

	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
	{
		if (dat->update_interval <= 0) {
			continue;
		}

		/* Skip if a download is already in progress for this dat */
		if (dat->downloading) {
			continue;
		}

		/* Interval gate: how often to check this dat for updates */
		if (dat->last_check != 0 && (now - dat->last_check) < (unsigned int)dat->update_interval) {
			continue;
		}
		dat->last_check = now;

		if (dat->is_url) {
#ifdef __linux__
			/* URL source: submit async download task (non-blocking) */
			dat->downloading = 1;

			/* Cache current domains before download (for diff-based reload) */


			struct geosite_download_arg *arg = zalloc(1, sizeof(*arg));
			if (arg == NULL) {
				tlog(TLOG_ERROR, "geosite: failed to allocate download arg for %s", dat->name);
				dat->downloading = 0;
				continue;
			}
			safe_strncpy(arg->name, dat->name, DNS_MAX_CNAME_LEN);
			safe_strncpy(arg->url, dat->url, DNS_MAX_PATH);
			safe_strncpy(arg->file, dat->file, DNS_MAX_PATH);
			safe_strncpy(arg->etag, dat->etag, sizeof(arg->etag));
			arg->diff_algo = geosite_updater.diff_algo;
			arg->is_url = 1;

			pthread_t tid;
			int ret = pthread_create(&tid, NULL, _geosite_download_thread, arg);
			if (ret != 0) {
				tlog(TLOG_ERROR, "geosite: failed to create download thread for %s: %s",
					 dat->name, strerror(errno));
				free(arg);
				dat->downloading = 0;
				continue;
			}
			pthread_detach(tid);
			tlog(TLOG_DEBUG, "geosite-dat %s: async download submitted (interval=%d)", dat->name, dat->update_interval);
#else
			/* Fallback: synchronous download on non-Linux platforms */
			tlog(TLOG_DEBUG, "checking geosite-dat %s for update (interval=%d, last=%u, now=%u)",
				dat->name, dat->update_interval, dat->last_update, now);
			if (_geosite_dat_update(dat) == 0) {
				dat->need_update = 1;
				has_local_update = 1;
			}
#endif
		} else {
			/* Local file: stat/hash change detection */
			if (_geosite_dat_update(dat) == 0) {
				dat->need_update = 1;
				has_local_update = 1;
			}
		}
	}

	/* For local files that were updated, do synchronous reload */
	if (has_local_update) {
		geosite_reload_rules();
	}

	return 0;
}

/* Mark a geosite-dat as updated (its file content was changed externally,
 * e.g. saved via the WebUI) and reload domain rules immediately, so the
 * change takes effect without waiting for the periodic check.
 * Returns 0 on success, -1 if the dat is not found. */
int geosite_dat_mark_updated(const char *name)
{
	return _geosite_request_commit(name, NULL, 0, -1);
}

/* Reload geosite rules into ART tree (internal, with mtime check control).
 * When skip_mtime_check is set, the mtime verification for URL sources is bypassed.
 * This is used by synchronous download paths where the file has already been
 * written and confirmed, avoiding a race between time(NULL) and stat().st_mtime. */
struct geosite_rule_stage {
	struct geosite_rule_stage *next;
	struct dns_conf_group *live;
	struct dns_conf_group candidate;
};

static int _geosite_clone_leaf(void *data, const unsigned char *key, uint32_t len, void *value)
{
	art_tree *tree = data;
	struct dns_domain_rule *rule = value;
	atomic32_inc(&rule->refcnt);
	art_insert(tree, key, len, rule);
	if (art_search(tree, key, len) != rule) { _config_domain_rule_free(rule); return -1; }
	return 0;
}

static void _geosite_stage_free(struct geosite_rule_stage *stage)
{
	while (stage) {
		struct geosite_rule_stage *next = stage->next;
		art_iter(&stage->candidate.domain_rule.tree, _config_domain_iter_free, NULL);
		art_tree_destroy(&stage->candidate.domain_rule.tree);
		free(stage); stage = next;
	}
}

static struct dns_conf_group *_geosite_stage_group(struct geosite_rule_stage **stages, struct dns_conf_group *live)
{
	struct geosite_rule_stage *stage = *stages;
	for (; stage; stage = stage->next) if (stage->live == live) return &stage->candidate;
	stage = calloc(1, sizeof(*stage));
	if (!stage) return NULL;
	stage->live = live;
	stage->candidate = *live;
	art_tree_init(&stage->candidate.domain_rule.tree);
	stage->next = *stages; *stages = stage;
	if (art_iter(&live->domain_rule.tree, _geosite_clone_leaf, &stage->candidate.domain_rule.tree)) return NULL;
	return &stage->candidate;
}

static int _geosite_reload_rules_internal(int skip_mtime_check)
{
	struct geosite_dat *dat = NULL;
	struct hlist_node *tmp = NULL;
	unsigned long i = 0;
	int has_update = 0;
	struct geosite_rule_stage *stages = NULL;

	/* Check if any dat needs update */
	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
	{
		if (dat->need_update) {
			has_update = 1;
			break;
		}
	}
	if (!has_update) {
		return 0;
	}

	/* For URL sources, check if download has completed by verifying file mtime */
	if (!skip_mtime_check) {
		hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
		{
			if (dat->need_update && dat->is_url) {
			struct stat st;
			if (stat(dat->file, &st) == 0 && (unsigned int)st.st_mtime != dat->last_update) {
				dat->last_update = st.st_mtime;
				tlog(TLOG_DEBUG, "geosite-dat %s: URL file updated (new_mtime=%u)", dat->name, dat->last_update);
			} else {
				/* File not actually changed (or stat failed), clear flag.
				 * Update last_update to time(NULL) to reset the interval timer,
				 * preventing immediate re-download on the next periodic check. */
				dat->need_update = 0;
				dat->downloading = 0;
				dat->last_update = time(NULL);
				const char *algo_name = (geosite_updater.diff_algo == GEOSITE_DIFF_CRC32) ? "crc32" :
				                        (geosite_updater.diff_algo == GEOSITE_DIFF_MD5)   ? "md5" : "mtime";
				tlog(TLOG_DEBUG, "geosite-dat %s: URL file no change (%s)", dat->name, algo_name);
			}
		}
	}

	} /* end skip_mtime_check block */

	/* Re-check after clearing stale flags */
	has_update = 0;
	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
	{
		if (dat->need_update) {
			has_update = 1;
			break;
		}
	}
	if (!has_update) {
		return 0;
	}

	/* Preload before modifying rules. Replays consume this exact parsed snapshot. */
	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node) {
		_domain_cache_free(&dat->new_domains);
		const char *path = dat == geosite_candidate_dat ? geosite_candidate_path : dat->file;
		if (_parse_geosite_file(path, _domain_cache_collect, &dat->new_domains)) {
			tlog(TLOG_ERROR, "geosite: candidate rejected, old rules retained (%s)", dat->name);
			goto fail_caches;
		}
		if (dat->new_domains.count == 0 && dat->old_domains.count > 0 &&
			(dat != geosite_candidate_dat || !geosite_candidate_allow_empty)) {
			tlog(TLOG_ERROR, "geosite: empty replacement requires explicit consent (%s)", dat->name);
			_geosite_set_error("empty_replacement: empty list rejected for '%s' (automatic updates keep previous rules)", dat->name);
			goto fail_caches;
		}
		_domain_cache_sort(&dat->old_domains);
		_domain_cache_sort(&dat->new_domains);
	}

	/* Identical domain sets need only publish the edited bytes/comments. Do not
	 * rebuild ART nodes, replay rules or flush DNS answers for a no-op update. */
	int domains_changed = 0;
	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node) {
		if (dat->old_domains.count != dat->new_domains.count) { domains_changed = 1; break; }
		for (int d = 0; d < dat->old_domains.count; d++) {
			if (strcmp(dat->old_domains.domains[d], dat->new_domains.domains[d])) { domains_changed = 1; break; }
		}
		if (domains_changed) break;
	}
	if (!domains_changed) {
		if (_geosite_publish_candidate()) goto fail_caches;
		hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node) {
			_domain_cache_free(&dat->new_domains);
			if (dat->need_update) { dat->need_update = 0; dat->downloading = 0; }
		}
		return 0;
	}

	struct geosite_domain_rule_entry *entry = NULL;
	struct geosite_domain_rule_entry *tmp_entry = NULL;
	int total_deleted = 0;
	int total_added = 0;
	int content_changed = 0;

	/* Collect changed dat names for log message */
	char changed_names[256] = {0};
	size_t changed_names_len = 0;
	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
	{
		if (!dat->need_update) {
			continue;
		}
		size_t remaining = sizeof(changed_names) - changed_names_len;
		int n = snprintf(changed_names + changed_names_len, remaining, "%s%s", changed_names_len ? ", " : "", dat->name);
		if (n < 0 || (size_t)n >= remaining) {
			changed_names[changed_names_len] = '\0';
			break;
		}
		changed_names_len += (size_t)n;
	}

	const char *algo_name = (geosite_updater.diff_algo == GEOSITE_DIFF_CRC32) ? "crc32" :
	                        (geosite_updater.diff_algo == GEOSITE_DIFF_MD5)   ? "md5" : "mtime";
	tlog(TLOG_INFO, "geosite: %s changed (%s), reloading domain rules", changed_names, algo_name);
	geosite_replaying = 1;
	list_for_each_entry_safe(entry, tmp_entry, &geosite_domain_rule_list, list)
	{
		tlog(TLOG_DEBUG, "geosite: reloading rules for set '%s' (argc=%d, group=%s)",
			 entry->set_name, entry->argc, entry->rule_group[0] ? entry->rule_group : "(default)");

		/*
		 * After config parsing, dns_conf_current_group_info is NULL
		 * (cleaned up by _config_current_group_pop_all in _dns_conf_load_post).
		 * We push a heap-allocated temp group_info so that
		 * _config_current_rule_group() returns the correct target rule.
		 * The temp group_info is properly freed after _config_domain_rules returns.
		 */
		struct dns_conf_group *target_rule = dns_conf_rule.default_conf;
		if (entry->rule_group[0] != '\0') {
			target_rule = _config_rule_group_get(entry->rule_group);
			if (target_rule == NULL) {
				_geosite_set_error("rule_replay: rule group '%s' not found", entry->rule_group);
				goto fail_caches;
			}
		}
		target_rule = _geosite_stage_group(&stages, target_rule);
		if (!target_rule) goto fail_caches;
		struct dns_conf_group_info *tmp_group = _config_push_temp_rule_group(target_rule);
		if (tmp_group == NULL) {
			tlog(TLOG_ERROR, "geosite: failed to push temp rule group for set '%s'", entry->set_name);
			goto fail_caches;
		}

		const char *set_ref_name = _geosite_extract_set_name(entry->set_name);
		if (set_ref_name == NULL) {
			goto re_add;
		}

		uint32_t set_key = hash_string(set_ref_name);
		struct geosite_set *set = NULL;
		hash_for_each_possible(geosite_set_table.sets, set, node, set_key)
		{
			if (strcmp(set->name, set_ref_name) == 0) {
				break;
			}
		}
		if (set != NULL) {
			struct geosite_dat *dat_ref = NULL;
			list_for_each_entry(dat_ref, &set->dat_list, dat_list)
			{
				struct geosite_dat *dat_entry = geosite_dat_get(dat_ref->name);
				if (dat_entry == NULL || !dat_entry->need_update) {
					if (dat_entry) geosite_dat_put(dat_entry);
					continue;
				}
				geosite_dat_put(dat_entry);

				/* Diff: delete rules for domains that existed in old but not in new.
				 * DNS cache entries for changed domains are flushed once after
				 * the reload completes (see content_changed below). */
				for (int d = 0; d < dat_entry->old_domains.count; d++) {
					const char *old_domain = dat_entry->old_domains.domains[d];
					if (_domain_cache_contains(&dat_entry->new_domains, old_domain)) {
						continue;
					}
					tlog(TLOG_DEBUG, "geosite: DELETE rule for domain '%s' (dat %s)",
						 old_domain, dat_entry->name);
					_config_domain_rule_delete(old_domain);
					total_deleted++;
				}
			}
		}

	re_add:
		{
			char **argv_copy = calloc(entry->argc, sizeof(char *));
			if (argv_copy != NULL) {
				memcpy(argv_copy, entry->argv, entry->argc * sizeof(char *));
				int applied = _config_domain_rules(NULL, entry->argc, argv_copy);
				free(argv_copy);
				if (applied) {
					_geosite_set_error("rule_replay: failed to apply domain rules for '%s'", entry->set_name);
					_config_pop_temp_rule_group(tmp_group);
					goto fail_caches;
				}
			} else {
				tlog(TLOG_ERROR, "geosite: failed to allocate argv copy for set '%s'", entry->set_name);
				_config_pop_temp_rule_group(tmp_group); goto fail_caches;
			}
		}

		tlog(TLOG_DEBUG, "geosite: reloaded rules for set '%s'", entry->set_name);

		/* Pop the temp group_info, restoring group stack state */
		_config_pop_temp_rule_group(tmp_group);
	}

	geosite_replaying = 0;
	if (_geosite_publish_candidate()) goto fail_caches;
	/* domains_changed is already computed from the sorted lists above and is
	 * guaranteed non-zero here (identical sets returned early). Bump policy_gen
	 * atomically with the rule-tree swap under the write lock so stale in-flight
	 * cache writes and pending coalescing are blocked even when duplicate entries
	 * exist in the old list. */
	content_changed = domains_changed;
	/* Swap all group roots under the write lock, then release the old trees
	 * outside the lock so concurrent readers (e.g. spawn_blocking rule checks)
	 * never observe freed ART nodes and are not stalled during teardown. */
	dns_conf_domain_rule_wrlock();
	for (struct geosite_rule_stage *stage = stages; stage; stage = stage->next) {
		art_tree old = stage->live->domain_rule.tree;
		stage->live->domain_rule.tree = stage->candidate.domain_rule.tree;
		stage->candidate.domain_rule.tree = old;
		stage->live->has_ip_rule_cname = stage->candidate.has_ip_rule_cname;
	}
	if (content_changed) {
		dns_match_policy_begin_flush();
	}
	dns_conf_domain_rule_wrunlock();
	_geosite_stage_free(stages); stages = NULL;
	/* Group stack is restored to NULL (post-config-parsing state) */

	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node)
	{
		int kept = 0;
		for (int d = 0; d < dat->old_domains.count; d++) {
			if (_domain_cache_contains(&dat->new_domains, dat->old_domains.domains[d])) {
				kept++;
			}
		}

		dat->need_update = 0;
		dat->downloading = 0;
		/* Swap: new_domains becomes old_domains for next reload cycle */
		_domain_cache_free(&dat->old_domains);
		dat->old_domains = dat->new_domains;
		dat->new_domains.domains = NULL;
		dat->new_domains.count = 0;
		total_added += dat->old_domains.count - kept;
		tlog(TLOG_DEBUG, "geosite: refreshed domain cache for dat '%s' (%d domains)",
			 dat->name, dat->old_domains.count);
	}

	/* Flush the DNS cache when content actually changed, so cached answers
	 * resolved under the previous rules do not mask the refreshed rules. */
	if (content_changed) {
		dns_cache_flush();
		dns_match_policy_end_flush();
	}

	tlog(TLOG_INFO, "geosite: reload complete, %d domains added, %d rules removed",
		 total_added, total_deleted);

	return 0;
 fail_caches:
	_geosite_set_error_default("reload: candidate rejected or publication failed");
	geosite_replaying = 0;
	_geosite_stage_free(stages);
	hash_for_each_safe(geosite_dat_table.dats, i, tmp, dat, node) _domain_cache_free(&dat->new_domains);
	return -1;
}

/* Workers stage files, but only the DNS thread publishes rule trees. */
struct geosite_commit_job {
	struct geosite_commit_job *next;
	const char *name;
	const char *candidate;
	int allow_empty;
	int generation;
	int done;
	int result;
	pthread_cond_t ready;
};
static pthread_mutex_t geosite_jobs_lock = PTHREAD_MUTEX_INITIALIZER;
static struct geosite_commit_job *geosite_jobs;


static int _geosite_commit(const char *name, const char *candidate, int allow_empty, int generation)
{
	struct geosite_dat *dat = name ? _geosite_dat_find_by_name(name) : NULL;
	if (name && !dat) {
		_geosite_set_error("not_found: geosite dat '%s' not found in config", name);
		return -1;
	}
	if (dat && generation >= 0 && atomic32_read(&dat->generation) != (uint32_t)generation) {
		_geosite_set_error("concurrent_update: geosite '%s' was modified while saving", name);
		return -1;
	}
	if (candidate) {
		geosite_validating_name = name;
		int valid = geosite_validate_file(candidate, allow_empty);
		geosite_validating_name = NULL;
		if (valid) {
			_geosite_set_error_default("invalid_content: empty or oversized candidate rejected for '%s'", name);
			return -1;
		}
	}
	int old_flag = dat ? dat->need_update : 0;
	if (dat) dat->need_update = 1;
	geosite_candidate_dat = candidate ? dat : NULL;
	geosite_candidate_path = candidate;
	geosite_candidate_allow_empty = allow_empty;
	int result = _geosite_reload_rules_internal(1);
	geosite_candidate_dat = NULL; geosite_candidate_path = NULL; geosite_candidate_allow_empty = 0;
	if (result) {
		_geosite_set_error_default("commit: candidate rejected or publication failed for '%s'", name ? name : "all");
		if (dat) dat->need_update = old_flag;
	}
	if (!result && dat && candidate) { atomic32_inc(&dat->generation); dat->etag[0] = 0; }
	return result;
}

void geosite_download_event_start(void)
{
	pthread_mutex_lock(&geosite_jobs_lock);
	geosite_main_thread = pthread_self();
	geosite_main_started = 1;
	geosite_main_ready = 1;
	pthread_mutex_unlock(&geosite_jobs_lock);
}

static void _geosite_cancel_jobs(void)
{
	pthread_mutex_lock(&geosite_jobs_lock);
	geosite_main_ready = 0;
	while (geosite_jobs) {
		struct geosite_commit_job *job = geosite_jobs;
		geosite_jobs = job->next;
		job->result = -1; job->done = 1;
		pthread_cond_signal(&job->ready);
	}
	pthread_mutex_unlock(&geosite_jobs_lock);
}

static int _geosite_request_commit(const char *name, const char *candidate, int allow_empty, int generation)
{
	/* Background commits only log their errors; clear stale ones so a later
	 * manual request cannot report an unrelated failure. */
	_geosite_error_reset();
	pthread_mutex_lock(&geosite_jobs_lock);
	if (!geosite_main_ready && geosite_main_started) {
		_geosite_set_error("unavailable: geosite commit thread is not ready");
		pthread_mutex_unlock(&geosite_jobs_lock);
		return -1;
	}
	if (!geosite_main_ready || pthread_equal(pthread_self(), geosite_main_thread)) {
		pthread_mutex_unlock(&geosite_jobs_lock);
		return _geosite_commit(name, candidate, allow_empty, generation);
	}
	struct geosite_commit_job job = {.name = name, .candidate = candidate, .allow_empty = allow_empty, .generation = generation,
		.ready = PTHREAD_COND_INITIALIZER};
	struct geosite_commit_job **tail = &geosite_jobs;
	while (*tail) tail = &(*tail)->next;
	*tail = &job;
#ifdef __linux__
	uint64_t value = 1;
	if (write(geosite_download_efd, &value, sizeof(value)) < 0 && errno != EAGAIN) {
		_geosite_set_error("commit: notify failed: %s", strerror(errno));
		*tail = NULL;
		pthread_mutex_unlock(&geosite_jobs_lock);
		pthread_cond_destroy(&job.ready);
		return -1;
	}
#endif
	while (!job.done) pthread_cond_wait(&job.ready, &geosite_jobs_lock);
	pthread_mutex_unlock(&geosite_jobs_lock);
	pthread_cond_destroy(&job.ready);
	return job.result;
}

int geosite_replace_file(const char *name, const char *candidate, int allow_empty)
{
	if (!name || !candidate) return -1;
	return _geosite_request_commit(name, candidate, allow_empty, -1);
}

/* Eventfd entry on the DNS main thread: publish queued candidates first. */
int geosite_reload_rules(void)
{
	pthread_mutex_lock(&geosite_jobs_lock);
	if (geosite_main_ready && !pthread_equal(pthread_self(), geosite_main_thread)) {
		pthread_mutex_unlock(&geosite_jobs_lock);
		return _geosite_request_commit(NULL, NULL, 0, -1);
	}
	while (geosite_jobs) {
		struct geosite_commit_job *job = geosite_jobs;
		geosite_jobs = job->next;
		pthread_mutex_unlock(&geosite_jobs_lock);
		int result = _geosite_commit(job->name, job->candidate, job->allow_empty, job->generation);
		pthread_mutex_lock(&geosite_jobs_lock);
		job->result = result; job->done = 1;
		pthread_cond_signal(&job->ready);
	}
	pthread_mutex_unlock(&geosite_jobs_lock);
	return _geosite_reload_rules_internal(0);
}

int geosite_set_foreach_domain(const char *set_name, geosite_domain_cb callback, void *priv)
{
	uint32_t key = hash_string(set_name);
	struct geosite_set *set = NULL;
	struct geosite_dat *dat_ref = NULL;
	int ret = 0;

	hash_for_each_possible(geosite_set_table.sets, set, node, key)
	{
		if (strcmp(set->name, set_name) == 0) {
			break;
		}
	}

	if (set == NULL) {
		tlog(TLOG_WARN, "geosite-set %s not found.", set_name);
		return -1;
	}

	list_for_each_entry(dat_ref, &set->dat_list, dat_list)
	{
		struct geosite_dat *dat = geosite_dat_get(dat_ref->name);
		if (dat == NULL) {
			tlog(TLOG_WARN, "geosite-dat %s referenced by %s not found.", dat_ref->name, set_name);
			continue;
		}

		/* Check if file exists */
		if (!geosite_replaying && access(dat->file, F_OK) != 0) {
			tlog(TLOG_WARN, "geosite-dat %s file %s not accessible.", dat->name, dat->file);
			geosite_dat_put(dat);
			continue;
		}

		if (geosite_replaying) {
			for (int d = 0; d < dat->new_domains.count; d++) {
				ret = callback(dat->new_domains.domains[d], priv);
				if (ret) break;
			}
		} else ret = _parse_geosite_file(dat->file, callback, priv);
		geosite_dat_put(dat);

		if (ret != 0) {
			return ret;
		}
	}

	return 0;
}

/* Iterate domains in a single geosite-dat */
int geosite_dat_foreach_domain(const char *dat_name, geosite_domain_cb callback, void *priv)
{
	struct geosite_dat *dat = geosite_dat_get(dat_name);
	if (dat == NULL) {
		tlog(TLOG_WARN, "geosite-dat %s not found.", dat_name);
		return -1;
	}

	if (!geosite_replaying && access(dat->file, F_OK) != 0) {
		tlog(TLOG_WARN, "geosite-dat %s file %s not accessible.", dat->name, dat->file);
		geosite_dat_put(dat);
		return -1;
	}

	int ret = 0;
	if (geosite_replaying) {
			for (int d = 0; d < dat->new_domains.count; d++) {
				ret = callback(dat->new_domains.domains[d], priv);
				if (ret) break;
			}
		} else ret = _parse_geosite_file(dat->file, callback, priv);
	geosite_dat_put(dat);

	return ret;
}

/* Config parser for geosite-dat directive */
int _config_geosite_dat(void *data, int argc, char *argv[])
{
	struct geosite_dat *dat = NULL;
	char name[DNS_MAX_CNAME_LEN] = {0};
	char file[DNS_MAX_PATH] = {0};
	int update_interval = geosite_updater.default_interval;
	int opt = 0;

	/* clang-format off */
	static struct option long_options[] = {
		{"name", required_argument, NULL, 'n'},
		{"file", required_argument, NULL, 'f'},
		{"interval", required_argument, NULL, 'i'},
		{NULL, 0, NULL, 0}
	};
	/* clang-format on */

	if (argc <= 1) {
		tlog(TLOG_ERROR, "geosite-dat: invalid parameter.");
		return -1;
	}

	/* Parse arguments: geosite-dat <name> <file> [interval] */
	/* argv[0] = "geosite-dat", argv[1] = name, argv[2] = file, argv[3] = interval */
	if (argc >= 2) {
		safe_strncpy(name, argv[1], DNS_MAX_CNAME_LEN);
	}
	if (argc >= 3) {
		safe_strncpy(file, argv[2], DNS_MAX_PATH);
	}
	if (argc >= 4) {
		update_interval = atoi(argv[3]);
		if (update_interval < 0) {
			update_interval = geosite_updater.default_interval;
		}
	}

	/* Also parse long options for backward compatibility */
	optind = 1;
	while (1) {
		opt = getopt_long_only(argc, argv, "n:f:i:", long_options, NULL);
		if (opt == -1) {
			break;
		}

		switch (opt) {
		case 'n':
			safe_strncpy(name, optarg, DNS_MAX_CNAME_LEN);
			break;
		case 'f':
			safe_strncpy(file, optarg, DNS_MAX_PATH);
			break;
		case 'i':
			update_interval = atoi(optarg);
			if (update_interval < 0) {
				update_interval = geosite_updater.default_interval;
			}
			break;
		default:
			break;
		}
	}

	if (name[0] == 0 || file[0] == 0) {
		tlog(TLOG_ERROR, "geosite-dat: name and file are required.");
		return -1;
	}

	/* Check if name already exists */
	uint32_t key = hash_string(name);
	struct geosite_dat *existing = NULL;
	hash_for_each_possible(geosite_dat_table.dats, existing, node, key)
	{
		if (strcmp(existing->name, name) == 0) {
			tlog(TLOG_WARN, "geosite-dat %s already exists, skipping.", name);
			return 0;
		}
	}

	dat = zalloc(1, sizeof(*dat));
	if (dat == NULL) {
		tlog(TLOG_ERROR, "geosite-dat: cannot allocate memory.");
		return -1;
	}

	INIT_LIST_HEAD(&dat->dat_list);
	atomic_set(&dat->refcnt, 1);
	safe_strncpy(dat->name, name, DNS_MAX_CNAME_LEN);
	dat->update_interval = update_interval;
	dat->is_url = _is_url(file);
	dat->last_update = 0;
	dat->need_update = 0;
	dat->etag[0] = '\0';
	dat->file_hash[0] = '\0';

	/* Helper: resolve data-dir (user configured or default {cwd}/data) */
	char resolved_data_dir[PATH_MAX] = {0};
	{
		if (geosite_updater.data_dir[0]) {
			safe_strncpy(resolved_data_dir, geosite_updater.data_dir, sizeof(resolved_data_dir));
		} else {
			char cwd[PATH_MAX];
			if (getcwd(cwd, sizeof(cwd)) != NULL) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
				snprintf(resolved_data_dir, sizeof(resolved_data_dir), "%s/data", cwd);
#pragma GCC diagnostic pop
				resolved_data_dir[sizeof(resolved_data_dir) - 2] = '\0';
			} else {
				safe_strncpy(resolved_data_dir, dns_conf_get_data_dir(), sizeof(resolved_data_dir));
			}
		}
	}

	if (!dat->is_url) {
		/* Local file: resolve path based on type (absolute / relative / bare filename) */
		if (file[0] == '/') {
			/* Case 1: Absolute path — use directly */
			safe_strncpy(dat->file, file, DNS_MAX_PATH);
		} else if (file[0] == '.' && (file[1] == '/' || file[1] == '\0' ||
		                              (file[1] == '.' && file[2] == '/'))) {
			/* Case 2: Relative path (./  or  ../) — join with data-dir */
			if (file[1] == '.' && file[2] == '/') {
				/* ../ relative: data-dir parent + rest */
				snprintf(dat->file, DNS_MAX_PATH, "%s/%s", resolved_data_dir, file);
			} else if (file[1] == '/') {
				/* ./ relative: data-dir + rest (skip ./) */
				snprintf(dat->file, DNS_MAX_PATH, "%s/%s", resolved_data_dir, file + 2);
			} else {
				/* just "." */
				safe_strncpy(dat->file, resolved_data_dir, DNS_MAX_PATH);
			}
		} else {
			/* Case 3: Bare filename (no path separator) — data-dir + filename */
			snprintf(dat->file, DNS_MAX_PATH, "%s/%s", resolved_data_dir, file);
		}

		/* Check if file exists */
		if (access(dat->file, F_OK) != 0) {
			tlog(TLOG_ERROR, "geosite-dat %s: file %s not accessible. %s", name, dat->file, strerror(errno));
			free(dat);
			return -1;
		}

		/* Record initial state based on diff-algo */
		if (geosite_updater.diff_algo == GEOSITE_DIFF_MTIME) {
			struct stat st;
			if (stat(dat->file, &st) == 0) {
				dat->last_update = st.st_mtime;
			}
		} else {
			/* Compute initial file hash for crc32/md5.
			 * last_update stores the file mtime as the change-detection
			 * baseline (same semantics as the mtime diff algo). */
			struct stat st;
			if (stat(dat->file, &st) == 0) {
				dat->last_update = st.st_mtime;
			} else {
				dat->last_update = time(NULL);
			}
			_compute_file_hash(dat->file, geosite_updater.diff_algo, dat->file_hash, sizeof(dat->file_hash));
		}

		/*
		 * Cache initial domain list for local files.
		 * This snapshot captures the domains that will be loaded into ART rules
		 * during the upcoming config parse. When the file is later modified
		 * externally, this cache serves as the "old" domain list for diffing,
		 * allowing us to detect and remove rules for deleted domains.
		 */
		_parse_geosite_file(dat->file, _domain_cache_collect, &dat->old_domains);
	} else {
		/* For URL, construct the local cache file path using data-dir */
		char url_domain[256] = {0};
		char url_filename[256] = {0};
		_extract_url_parts(file, url_domain, sizeof(url_domain), url_filename, sizeof(url_filename));

		char cache_file[DNS_MAX_PATH];
		if (url_filename[0]) {
			snprintf(cache_file, sizeof(cache_file), "%s/%s-%s", resolved_data_dir, url_domain, url_filename);
		} else {
			snprintf(cache_file, sizeof(cache_file), "%s/geosite-%s.list", resolved_data_dir, name);
		}
		safe_strncpy(dat->file, cache_file, DNS_MAX_PATH);

		/* Store the original URL */
		safe_strncpy(dat->url, file, DNS_MAX_PATH);

		/* Ensure data directory exists */
		if (access(resolved_data_dir, F_OK) != 0) {
			mkdir(resolved_data_dir, 0755);
		}

		if (access(dat->file, F_OK) != 0) {
			/* No local cache — skip blocking download, let async updater handle it.
			 * Set last_update=0 so geosite_check_and_download() triggers download immediately. */
			dat->last_update = 0;
		} else {
			/* Local cache exists — use it immediately (fast startup) */
			dat->last_update = time(NULL);
			if (geosite_updater.diff_algo != GEOSITE_DIFF_MTIME) {
				_compute_file_hash(dat->file, geosite_updater.diff_algo, dat->file_hash, sizeof(dat->file_hash));
			}

			/* Snapshot cached domains so sync download paths (check-domain-rule,
			 * WebUI download button) can diff old vs new content. Without this
			 * snapshot the diff always reports "all domains added", triggering a
			 * spurious dns_cache_flush() on every identical-content reload. */
			_parse_geosite_file(dat->file, _domain_cache_collect, &dat->old_domains);
		}
	}

	hash_add(geosite_dat_table.dats, &dat->node, key);

	tlog(TLOG_DEBUG, "geosite-dat %s registered: file=%s, interval=%d, is_url=%d",
		dat->name, dat->is_url ? dat->url : dat->file, dat->update_interval, dat->is_url);

	return 0;
}

/* Config parser for geosite-updater directive */
int _config_geosite_updater(void *data, int argc, char *argv[])
{
	int opt = 0;
	int interval = -1;

	/* clang-format off */
	static struct option long_options[] = {
		{"diff-algo", required_argument, NULL, 'a'},
		{"http-use-etag", required_argument, NULL, 'e'},
		{"user-agent", required_argument, NULL, 'u'},
		{"data-dir", required_argument, NULL, 'd'},
		{"http-timeout", required_argument, NULL, 't'},
		{"http-retry", required_argument, NULL, 'r'},
		{"http-retry-intval", required_argument, NULL, 'R'},
		{NULL, 0, NULL, 0}
	};
	/* clang-format on */

	/* First positional argument (if any) is the default interval */
	if (argc >= 2 && argv[1][0] != '-') {
		interval = atoi(argv[1]);
		if (interval < 0) {
			interval = GEOSITE_DEFAULT_UPDATE_INTERVAL;
		}
	}

	/* Parse long options */
	optind = 1;
	while (1) {
		opt = getopt_long_only(argc, argv, "a:e:u:d:t:r:R:", long_options, NULL);
		if (opt == -1) {
			break;
		}

		switch (opt) {
		case 'a':
			/* diff-algo: mtime, crc32, md5 */
			if (strcasecmp(optarg, "mtime") == 0) {
				geosite_updater.diff_algo = GEOSITE_DIFF_MTIME;
			} else if (strcasecmp(optarg, "crc32") == 0) {
				geosite_updater.diff_algo = GEOSITE_DIFF_CRC32;
			} else if (strcasecmp(optarg, "md5") == 0) {
				geosite_updater.diff_algo = GEOSITE_DIFF_MD5;
			} else {
				tlog(TLOG_WARN, "geosite-updater: unknown diff-algo '%s', using mtime", optarg);
				geosite_updater.diff_algo = GEOSITE_DIFF_MTIME;
			}
			break;
		case 'e':
			/* http-use-etag: yes/no */
			if (strcasecmp(optarg, "yes") == 0 || strcasecmp(optarg, "1") == 0 || strcasecmp(optarg, "true") == 0) {
				geosite_updater.use_etag = 1;
			} else {
				geosite_updater.use_etag = 0;
			}
			break;
		case 'u':
			/* user-agent */
			safe_strncpy(geosite_updater.user_agent, optarg, sizeof(geosite_updater.user_agent));
			break;
		case 'd':
			/* data-dir */
			safe_strncpy(geosite_updater.data_dir, optarg, sizeof(geosite_updater.data_dir));
			break;
		case 't':
			/* http-timeout */
			geosite_updater.http_timeout = atoi(optarg);
			if (geosite_updater.http_timeout <= 0) {
				geosite_updater.http_timeout = 300;
			}
			break;
		case 'r':
			/* http-retry */
			geosite_updater.http_retry = atoi(optarg);
			if (geosite_updater.http_retry < 0) {
				geosite_updater.http_retry = 0;
			}
			if (geosite_updater.http_retry > 5) {
				geosite_updater.http_retry = 5;
			}
			break;
		case 'R':
			/* http-retry-intval: seconds between retries */
			geosite_updater.http_retry_interval = atoi(optarg);
			if (geosite_updater.http_retry_interval < 1) {
				geosite_updater.http_retry_interval = 1;
			}
			if (geosite_updater.http_retry_interval > 60) {
				geosite_updater.http_retry_interval = 60;
			}
			break;
		default:
			break;
		}
	}

	/* Apply default interval if specified */
	if (interval >= 0) {
		geosite_updater.default_interval = interval;
	}

	tlog(TLOG_DEBUG,
		"geosite-updater configured: interval=%d, diff_algo=%s, use_etag=%d, "
		"http_timeout=%d, http_retry=%d, http_retry_interval=%d",
		geosite_updater.default_interval,
		geosite_updater.diff_algo == GEOSITE_DIFF_MTIME ? "mtime" : geosite_updater.diff_algo == GEOSITE_DIFF_CRC32 ? "crc32" : "md5",
		geosite_updater.use_etag,
		geosite_updater.http_timeout,
		geosite_updater.http_retry,
		geosite_updater.http_retry_interval);

	return 0;
}

/* Config parser for geosite-set directive */
int _config_geosite_set(void *data, int argc, char *argv[])
{
	struct geosite_set *set = NULL;
	struct geosite_dat *dat_ref = NULL;
	char set_name[DNS_MAX_CNAME_LEN] = {0};
	int i;

	if (argc <= 1) {
		tlog(TLOG_ERROR, "geosite-set: invalid parameter.");
		return -1;
	}

	/* Parse: geosite-set <set_name> <geosite1> <geosite2> ... */
	/* argv[0] = "geosite-set", argv[1] = set_name, argv[2+] = geosite names */
	safe_strncpy(set_name, argv[1], DNS_MAX_CNAME_LEN);

	if (set_name[0] == 0) {
		tlog(TLOG_ERROR, "geosite-set: set name is required.");
		return -1;
	}

	/* Check if set already exists */
	uint32_t key = hash_string(set_name);
	hash_for_each_possible(geosite_set_table.sets, set, node, key)
	{
		if (strcmp(set->name, set_name) == 0) {
			tlog(TLOG_WARN, "geosite-set %s already exists, skipping.", set_name);
			return 0;
		}
	}

	set = zalloc(1, sizeof(*set));
	if (set == NULL) {
		tlog(TLOG_ERROR, "geosite-set: cannot allocate memory.");
		return -1;
	}

	INIT_LIST_HEAD(&set->dat_list);
	INIT_HLIST_NODE(&set->node);
	safe_strncpy(set->name, set_name, DNS_MAX_CNAME_LEN);

	/* Add references to geosite-dat entries (start from argv[2]) */
	for (i = 2; i < argc; i++) {
		struct geosite_dat *dat = geosite_dat_get(argv[i]);
		if (dat == NULL) {
			tlog(TLOG_WARN, "geosite-set %s: geosite-dat %s not found, will be resolved later.",
				set_name, argv[i]);
			/* Store as temporary reference, will be resolved later */
		}

		dat_ref = zalloc(1, sizeof(*dat_ref));
		if (dat_ref == NULL) {
			tlog(TLOG_ERROR, "geosite-set: cannot allocate dat reference.");
			free(set);
			return -1;
		}

		INIT_LIST_HEAD(&dat_ref->dat_list);
		safe_strncpy(dat_ref->name, argv[i], DNS_MAX_CNAME_LEN);
		dat_ref->is_url = 0;
		dat_ref->update_interval = 0;

		if (dat) {
			/* Copy file path if dat exists */
			safe_strncpy(dat_ref->file, dat->file, DNS_MAX_PATH);
			dat_ref->is_url = dat->is_url;
			dat_ref->update_interval = dat->update_interval;
			geosite_dat_put(dat);
		}

		list_add_tail(&dat_ref->dat_list, &set->dat_list);
	}

	hash_add(geosite_set_table.sets, &set->node, key);

	/* Also register to domain_set_name_table for domain-rules usage */
	_config_domain_set_geosite_add(set_name);

	tlog(TLOG_DEBUG, "geosite-set %s registered with %d geosite(s)", set_name, argc - 2);

	return 0;
}

/* Build a JSON array of all geosite-dat entries for the UI plugin.
 * Returns a malloc'd JSON string that the caller must free, or NULL on error.
 * Format: [{"name":"xxx","path":"/abs/path","url":"https://...","is_url":1}, ...]
 * For local files: url is omitted.
 * For URL sources: path is the local cache file path. */
char *geosite_dat_list_to_json(void)
{
	/* First pass: count entries and calculate buffer size */
	int count = 0;
	size_t buf_size = 4; /* "[]" + null */
	struct geosite_dat *dat = NULL;
	unsigned long i;

	hash_for_each(geosite_dat_table.dats, i, dat, node)
	{
		count++;
		buf_size += 128; /* overhead for JSON structure per entry */
		buf_size += strlen(dat->name);
		buf_size += strlen(dat->file);
		if (dat->is_url) {
			buf_size += strlen(dat->url);
		}
	}

	if (count == 0) {
		char *empty = malloc(3);
		if (empty) {
			snprintf(empty, 3, "[]");
		}
		return empty;
	}

	char *buf = malloc(buf_size);
	if (buf == NULL) {
		return NULL;
	}

	int offset = 0;
	offset += snprintf(buf + offset, buf_size - offset, "[");

	int first = 1;
	hash_for_each(geosite_dat_table.dats, i, dat, node)
	{
		if (!first) {
			offset += snprintf(buf + offset, buf_size - offset, ",");
		}
		first = 0;

		/* JSON-escape the name and paths */
		offset += snprintf(buf + offset, buf_size - offset,
			"{\"name\":\"%s\",\"path\":\"%s\"",
			dat->name, dat->file);

		if (dat->is_url) {
			offset += snprintf(buf + offset, buf_size - offset,
				",\"url\":\"%s\",\"is_url\":1", dat->url);
		} else {
			offset += snprintf(buf + offset, buf_size - offset,
				",\"is_url\":0");
		}

		offset += snprintf(buf + offset, buf_size - offset, "}");
	}

	offset += snprintf(buf + offset, buf_size - offset, "]");

	return buf;
}

/* Binary GeoSite uses the existing HTTP settings and file publication primitive,
 * but never enters the text caches, set expansion, or ART replay machinery. */
static struct {
	struct geosite_dat source;
	pthread_mutex_t mutex;
	pthread_cond_t wake;
	pthread_t worker;
	int configured, ready, started, pending, busy, stop, force;
	unsigned long request_gen, handled_gen;
	int last_result;
	unsigned last_check;
	size_t total_groups, total_rules;
	char content_hash[64];
} binary_db = {.mutex = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER};

int _config_geosite_db(void *data, int argc, char *argv[])
{
	(void)data;
	if (binary_db.configured || argc < 2 || argc > 3 || strlen(argv[1]) >= DNS_MAX_PATH)
		return -1;
	struct geosite_dat *d = &binary_db.source;
	d->update_interval = geosite_updater.default_interval;
	if (argc == 3) {
		char *end;
		errno = 0;
		long seconds = strtol(argv[2], &end, 10);
		if (errno || *end || seconds < 0 || seconds > INT_MAX)
			return -1;
		d->update_interval = (int)seconds;
	}
	safe_strncpy(d->name, "geosite-db", sizeof(d->name));
	d->is_url = _is_url(argv[1]);
#ifndef USE_CURL
	if (d->is_url) {
		tlog(TLOG_ERROR, "geosite-db: URL sources require a libcurl-enabled build");
		return -1;
	}
#endif
	const char *base = geosite_updater.data_dir[0] ? geosite_updater.data_dir : "./data";
	if (d->is_url) {
		safe_strncpy(d->url, argv[1], sizeof(d->url));
		if (mkdir(base, 0755) && errno != EEXIST)
			return -1;
		if (snprintf(d->file, sizeof(d->file), "%s/geosite-db.dat", base) >= (int)sizeof(d->file))
			return -1;
	} else if (argv[1][0] == '/') {
		safe_strncpy(d->file, argv[1], sizeof(d->file));
	} else {
		if (snprintf(d->file, sizeof(d->file), "%s/%s", base, argv[1]) >= (int)sizeof(d->file))
			return -1;
	}
	binary_db.configured = 1;
	return 0;
}
static int binary_db_stopping(void)
{
	pthread_mutex_lock(&binary_db.mutex);
	int stop = binary_db.stop;
	pthread_mutex_unlock(&binary_db.mutex);
	return stop;
}
static int binary_db_wait_retry(void)
{
	struct timespec until;
	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += geosite_updater.http_retry_interval;
	pthread_mutex_lock(&binary_db.mutex);
	if (!binary_db.stop)
		pthread_cond_timedwait(&binary_db.wake, &binary_db.mutex, &until);
	int stop = binary_db.stop;
	pthread_mutex_unlock(&binary_db.mutex);
	return stop;
}
static int binary_db_copy(const char *from, const char *to, struct stat *src_st)
{
	int input = _geosite_open_file_limit(from, GEOSITE_DB_MAX_FILE_SIZE);
	int output = open(to, O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC);
	if (input < 0 || output < 0) {
		if (input >= 0)
			close(input);
		if (output >= 0)
			close(output);
		return -1;
	}
	struct stat before, after;
	if (fstat(input, &before)) {
		close(input);
		close(output);
		return -1;
	}
	int result = 0;
	size_t total = 0;
	char buffer[32768];
	ssize_t n;
	while ((n = read(input, buffer, sizeof(buffer))) > 0) {
		total += (size_t)n;
		if (total > GEOSITE_DB_MAX_FILE_SIZE) {
			result = -1;
			break;
		}
		ssize_t pos = 0;
		while (pos < n) {
			ssize_t written = write(output, buffer + pos, (size_t)(n - pos));
			if (written <= 0) {
				result = -1;
				break;
			}
			pos += written;
		}
		if (result)
			break;
	}
	if (n < 0 || fstat(input, &after) || before.st_size != after.st_size ||
		before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
		before.st_ctim.tv_sec != after.st_ctim.tv_sec || before.st_ctim.tv_nsec != after.st_ctim.tv_nsec ||
		fsync(output))
		result = -1;
	if (close(output))
		result = -1;
	close(input);
	if (result == 0 && src_st != NULL)
		*src_st = after;
	return result;
}
static void *binary_db_worker(void *unused);
/* Caller holds binary_db.mutex. */
static int binary_db_ensure_worker(void)
{
	if (binary_db.started)
		return 0;
	if (pthread_create(&binary_db.worker, NULL, binary_db_worker, NULL)) {
		tlog(TLOG_ERROR, "geosite-db: cannot start refresh worker");
		return -1;
	}
	binary_db.started = 1;
	return 0;
}
struct _geosite_raw_reader {
	const unsigned char *p, *end;
};
static int _geosite_raw_varint(struct _geosite_raw_reader *r, uint64_t *v)
{
	*v = 0;
	for (unsigned i = 0; i < 10; i++) {
		if (r->p == r->end)
			return -1;
		unsigned b = *r->p++;
		if (i == 9 && b > 1)
			return -1;
		*v |= (uint64_t)(b & 127) << (7 * i);
		if (!(b & 128))
			return 0;
	}
	return -1;
}
static int _geosite_raw_bytes(struct _geosite_raw_reader *r, struct _geosite_raw_reader *sub)
{
	uint64_t n;
	if (_geosite_raw_varint(r, &n) < 0 || n > (uint64_t)(r->end - r->p))
		return -1;
	sub->p = r->p;
	sub->end = r->p + (size_t)n;
	r->p = sub->end;
	return 0;
}
static int _geosite_raw_skip(struct _geosite_raw_reader *r, unsigned wire)
{
	uint64_t v;
	switch (wire) {
	case 0:
		return _geosite_raw_varint(r, &v);
	case 1:
		if ((size_t)(r->end - r->p) < 8)
			return -1;
		r->p += 8;
		return 0;
	case 2: {
		struct _geosite_raw_reader sub;
		return _geosite_raw_bytes(r, &sub);
	}
	case 5:
		if ((size_t)(r->end - r->p) < 4)
			return -1;
		r->p += 4;
		return 0;
	default:
		return -1;
	}
}
/* Count categories and rule entries in the full DAT without decoding rule
 * payloads or keeping any unselected group in memory (mirrors libgeosite's
 * protobuf boundary checks). Called once per accepted candidate. */
static int _geosite_db_count_raw(const char *path, size_t *groups_out, size_t *rules_out)
{
	*groups_out = 0;
	*rules_out = 0;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
		(uint64_t)st.st_size > GEOSITE_DB_MAX_FILE_SIZE) {
		close(fd);
		return -1;
	}
	size_t len = (size_t)st.st_size;
	unsigned char *buf = malloc(len);
	if (!buf) {
		close(fd);
		return -1;
	}
	size_t got = 0;
	while (got < len) {
		ssize_t n = read(fd, buf + got, len - got);
		if (n <= 0) {
			free(buf);
			close(fd);
			return -1;
		}
		got += (size_t)n;
	}
	close(fd);
	struct _geosite_raw_reader r = {buf, buf + len};
	size_t groups = 0, rules = 0;
	int result = -1;
	while (r.p < r.end) {
		uint64_t key;
		if (_geosite_raw_varint(&r, &key) < 0)
			goto out;
		unsigned field = (unsigned)(key >> 3), wire = (unsigned)(key & 7);
		if (field != 1) {
			if (_geosite_raw_skip(&r, wire) < 0)
				goto out;
			continue;
		}
		if (wire != 2 || ++groups > 100000)
			goto out;
		struct _geosite_raw_reader g;
		if (_geosite_raw_bytes(&r, &g) < 0)
			goto out;
		while (g.p < g.end) {
			uint64_t gkey;
			if (_geosite_raw_varint(&g, &gkey) < 0)
				goto out;
			unsigned gfield = (unsigned)(gkey >> 3), gwire = (unsigned)(gkey & 7);
			if (gfield == 1) {
				struct _geosite_raw_reader name;
				if (gwire != 2 || _geosite_raw_bytes(&g, &name) < 0)
					goto out;
			} else if (gfield == 2) {
				struct _geosite_raw_reader payload;
				if (gwire != 2 || _geosite_raw_bytes(&g, &payload) < 0 || ++rules > 2000000)
					goto out;
			} else if (_geosite_raw_skip(&g, gwire) < 0) {
				goto out;
			}
		}
	}
	if (groups == 0)
		goto out;
	*groups_out = groups;
	*rules_out = rules;
	result = 0;
out:
	free(buf);
	return result;
}
static unsigned long long _geosite_process_rss_bytes(void)
{
	FILE *fp = fopen("/proc/self/status", "r");
	if (!fp)
		return 0;
	char line[256];
	unsigned long long kb = 0;
	while (fgets(line, sizeof(line), fp)) {
		if (strncmp(line, "VmRSS:", 6) == 0) {
			if (sscanf(line + 6, "%llu", &kb) != 1)
				kb = 0;
			break;
		}
	}
	fclose(fp);
	return kb * 1024ULL;
}
/* Called only by startup or the single joinable worker. Persist before a no-fail
 * pointer exchange. Diff follows geosite-updater's algorithm (MD5 for URL sources
 * so ETag/hash detection is not fooled by same-mtime downloads).
 * `d->etag` is owned exclusively by startup / this worker thread. */
static int binary_db_refresh(int startup, int force, int *updated)
{
	if (updated)
		*updated = 0;
	struct geosite_dat *d = &binary_db.source;
	if (force)
		d->etag[0] = 0;
	char workspace[DNS_MAX_PATH];
	const char *tmpdir = getenv("TMPDIR");
	if (!tmpdir || !*tmpdir)
		tmpdir = "/tmp";
	int path_len = snprintf(workspace, sizeof(workspace), "%s/smartdns-geosite-db.XXXXXX", tmpdir);
	if (path_len < 0 || path_len >= (int)sizeof(workspace) || !mkdtemp(workspace))
		return -1;
	char input[DNS_MAX_PATH], candidate[DNS_MAX_PATH + 32] = "";
	path_len = snprintf(input, sizeof(input), "%s/input", workspace);
	if (path_len < 0 || path_len >= (int)sizeof(input)) {
		rmdir(workspace);
		return -1;
	}
	int fd = open(input, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		rmdir(workspace);
		return -1;
	}
	close(fd);
	int result = -1;
	int fetched = d->is_url && (!startup || access(d->file, F_OK) != 0);
	char etag[128] = "";
	struct stat src_st;
	memset(&src_st, 0, sizeof(src_st));
	if (fetched) {
		int rc = -1;
		for (int attempt = 0; attempt <= geosite_updater.http_retry; attempt++) {
			if (binary_db_stopping())
				goto out;
			etag[0] = 0;
#ifdef USE_CURL
			binary_transfer = 1;
			rc = _download_file(d->url, input, (startup || force || access(d->file, F_OK)) ? "" : d->etag, etag);
			binary_transfer = 0;
#else
			rc = -1;
#endif
			if (rc >= 0 || attempt == geosite_updater.http_retry)
				break;
			if (binary_db_wait_retry())
				goto out;
		}
		if (rc == 1) {
			/* An unsolicited 304 cannot initialize an absent database. */
			result = startup ? -1 : 0;
			goto out;
		}
		if (rc) {
			_geosite_set_error_default("binary_db: download failed for '%s'", d->url);
			goto out;
		}
	} else if (binary_db_copy(d->file, input, &src_st)) {
		_geosite_set_error_default("binary_db: cannot copy local database file '%s'", d->file);
		goto out;
	}
	char hash[64] = "";
	/* Use one deterministic algorithm for both the startup cache baseline and
	 * downloaded candidates. URL sources cannot use mtime (temp files always
	 * have a fresh mtime), so fall back to MD5 in that case. */
	enum geosite_diff_algo algo = (d->is_url && geosite_updater.diff_algo == GEOSITE_DIFF_MTIME)
									 ? GEOSITE_DIFF_MD5 : geosite_updater.diff_algo;
	if (algo == GEOSITE_DIFF_MTIME) {
		/* Use the validated fstat of the actual source file (d->file), not the
		 * newly-created temp copy `input`, so unchanged local files do not
		 * trigger spurious reloads and cache flushes. */
		snprintf(hash, sizeof(hash), "%llu:%llu:%llu", (unsigned long long)src_st.st_mtim.tv_sec,
				 (unsigned long long)src_st.st_mtim.tv_nsec, (unsigned long long)src_st.st_size);
	} else if (_compute_file_hash(input, algo, hash, sizeof(hash))) {
		goto out;
	}
	if (!startup && !strcmp(hash, binary_db.content_hash)) {
		if (fetched)
			safe_strncpy(d->etag, etag, sizeof(d->etag));
		result = 0;
		goto out;
	}
	const char *load_path = input;
	if (fetched) {
		char parent[DNS_MAX_PATH];
		safe_strncpy(parent, d->file, sizeof(parent));
		char *slash = strrchr(parent, '/');
		if (slash) {
			if (slash == parent)
				slash[1] = 0;
			else
				*slash = 0;
		} else
			safe_strncpy(parent, ".", sizeof(parent));
		if (snprintf(candidate, sizeof(candidate), "%s/.geosite-db-XXXXXX", parent) >= (int)sizeof(candidate))
			goto out;
		fd = mkstemp(candidate);
		if (fd < 0) {
			candidate[0] = 0;
			goto out;
		}
		close(fd);
		if (binary_db_copy(input, candidate, NULL))
			goto out;
		load_path = candidate;
	}
	struct dns_match_runtime *runtime = dns_match_prepare(load_path);
	if (!runtime) {
		_geosite_set_error_default("binary_db: candidate rejected or required category missing");
		goto out;
	}
	if (binary_db_stopping()) {
		dns_match_release(runtime);
		_geosite_set_error_default("binary_db: cannot publish candidate file");
		goto out;
	}
	/* Count total groups/rules on `load_path` BEFORE `_geosite_publish_file()`
	 * renames `candidate` away to `d->file`, so URL updates record exact stats. */
	size_t total_groups = 0, total_rules = 0;
	int counted = (_geosite_db_count_raw(load_path, &total_groups, &total_rules) == 0);
	if (binary_db_stopping() || (fetched && _geosite_publish_file(d, candidate, 0))) {
		dns_match_release(runtime);
		_geosite_set_error_default("binary_db: cannot publish candidate file");
		goto out;
	}
	if (fetched)
		candidate[0] = 0;
	dns_match_publish(runtime);
	if (counted) {
		pthread_mutex_lock(&binary_db.mutex);
		binary_db.total_groups = total_groups;
		binary_db.total_rules = total_rules;
		pthread_mutex_unlock(&binary_db.mutex);
	}
	if (updated)
		*updated = 1;
	safe_strncpy(binary_db.content_hash, hash, sizeof(binary_db.content_hash));
	if (fetched)
		safe_strncpy(d->etag, etag, sizeof(d->etag));
	tlog(TLOG_INFO, "geosite-db: validated generation published from %s", d->file);
	result = 0;
out:
	if (candidate[0])
		unlink(candidate);
	unlink(input);
	rmdir(workspace);
	if (result)
		tlog(TLOG_WARN, "geosite-db: candidate rejected or publication failed; previous runtime retained%s",
			 d->is_url ? "; managed cache retained" : "; externally modified input is not restored");
	return result;
}
static void *binary_db_worker(void *unused)
{
	(void)unused;
	pthread_mutex_lock(&binary_db.mutex);
	for (;;) {
		while (!binary_db.pending && !binary_db.stop)
			pthread_cond_wait(&binary_db.wake, &binary_db.mutex);
		if (binary_db.stop)
			break;
		unsigned long claimed_gen = binary_db.request_gen;
		int claimed_force = binary_db.force;
		binary_db.pending = 0;
		binary_db.force = 0;
		binary_db.busy = 1;
		pthread_mutex_unlock(&binary_db.mutex);
		int updated = 0;
		int rc = binary_db_refresh(0, claimed_force, &updated);
		pthread_mutex_lock(&binary_db.mutex);
		binary_db.busy = 0;
		binary_db.last_result = rc == 0 ? (updated ? 1 : 0) : -1;
		binary_db.handled_gen = claimed_gen;
		pthread_cond_broadcast(&binary_db.wake);
	}
	pthread_mutex_unlock(&binary_db.mutex);
	return NULL;
}
int geosite_db_start(void)
{
	if (!binary_db.configured) {
		if (dns_match_needs_database()) {
			tlog(TLOG_ERROR, "geosite-db: category rules require a geosite-db source");
			return -1;
		}
		return 0;
	}
	if (binary_db_refresh(1, 0, NULL))
		return -1;
	/* Configuration runs before daemon fork: start the worker only in the live
	 * main loop, never fork a process that already owns this thread. */
	binary_db.ready = 1;
	binary_db.last_check = (unsigned)time(NULL);
	return 0;
}
void geosite_db_live_start(void)
{
    /* Persisted answers predate the current DAT/configuration. Do not serve them
     * as current-policy answers; subsequent writes use the generation guard. */
    if (binary_db.ready) dns_cache_flush();
}
void geosite_db_tick(void)
{
	if (!binary_db.ready || binary_db.source.update_interval <= 0)
		return;
	unsigned now = (unsigned)time(NULL);
	pthread_mutex_lock(&binary_db.mutex);
	if (binary_db_ensure_worker() == 0 && !binary_db.busy && !binary_db.pending &&
		now - binary_db.last_check >= (unsigned)binary_db.source.update_interval) {
		binary_db.last_check = now;
		binary_db.pending = 1;
		pthread_cond_signal(&binary_db.wake);
	}
	pthread_mutex_unlock(&binary_db.mutex);
}
#define GEOSITE_DB_SYNC_TIMEOUT_SEC 60
/* Synchronously run one diff-checked refresh on the single worker thread.
 * Returns 1 if a new selective generation was published, 0 if unchanged, -1 on error/timeout. */
int geosite_db_update_sync(int force)
{
	_geosite_error_reset();
	struct timespec deadline;
	clock_gettime(CLOCK_REALTIME, &deadline);
	deadline.tv_sec += GEOSITE_DB_SYNC_TIMEOUT_SEC;

	pthread_mutex_lock(&binary_db.mutex);
	if (!binary_db.configured || !binary_db.ready || binary_db.stop) {
		pthread_mutex_unlock(&binary_db.mutex);
		return -1;
	}
	if (binary_db_ensure_worker()) {
		pthread_mutex_unlock(&binary_db.mutex);
		return -1;
	}
	unsigned long gen;
	if (binary_db.pending) {
		/* Coalesce onto an already-queued refresh; escalate force without clearing it. */
		gen = binary_db.request_gen;
		if (gen == binary_db.handled_gen)
			gen = ++binary_db.request_gen;
		if (force)
			binary_db.force = 1;
	} else {
		gen = ++binary_db.request_gen;
		if (force)
			binary_db.force = 1;
		binary_db.pending = 1;
	}
	pthread_cond_signal(&binary_db.wake);
	while (binary_db.handled_gen < gen && !binary_db.stop) {
		if (pthread_cond_timedwait(&binary_db.wake, &binary_db.mutex, &deadline) == ETIMEDOUT)
			break;
	}
	int timed_out = (!binary_db.stop && binary_db.handled_gen < gen);
	int result = (binary_db.stop || timed_out) ? -1 : binary_db.last_result;
	pthread_mutex_unlock(&binary_db.mutex);
	if (timed_out)
		_geosite_set_error("binary_db: timed out waiting for refresh worker");
	return result;
}
static void _geosite_json_str(const char *src, char *dst, size_t dst_size)
{
	size_t out = 0;
	if (!src)
		src = "";
	for (const unsigned char *p = (const unsigned char *)src; *p && out + 7 < dst_size; p++) {
		if (*p == '"' || *p == '\\') {
			dst[out++] = '\\';
			dst[out++] = (char)*p;
		} else if (*p < 0x20) {
			int n = snprintf(dst + out, dst_size - out, "\\u%04x", *p);
			if (n > 0 && (size_t)n < dst_size - out)
				out += (size_t)n;
		} else {
			dst[out++] = (char)*p;
		}
	}
	dst[out] = '\0';
}
/* Status JSON for the WebUI. Counts are read from the active selective runtime;
 * no additional groups are decoded or loaded. Returns malloc'd string or NULL. */
char *geosite_db_info_to_json(void)
{
	int configured = 0;
	int is_url = 0;
	size_t total_groups = 0, total_rules = 0;
	char src_file[DNS_MAX_PATH] = "";
	char src_url[DNS_MAX_PATH] = "";

	pthread_mutex_lock(&binary_db.mutex);
	configured = binary_db.configured;
	if (configured) {
		is_url = binary_db.source.is_url ? 1 : 0;
		total_groups = binary_db.total_groups;
		total_rules = binary_db.total_rules;
		safe_strncpy(src_file, binary_db.source.file, sizeof(src_file));
		safe_strncpy(src_url, binary_db.source.url, sizeof(src_url));
	}
	pthread_mutex_unlock(&binary_db.mutex);

	if (!configured) {
		char *empty = malloc(5);
		if (empty)
			snprintf(empty, 5, "null");
		return empty;
	}
	struct stat st;
	char modified[32] = "";
	unsigned long long size = 0;
	if (stat(src_file, &st) == 0) {
		size = (unsigned long long)st.st_size;
		time_t mtime = st.st_mtime;
		struct tm utc;
		if (gmtime_r(&mtime, &utc))
			strftime(modified, sizeof(modified), "%Y-%m-%dT%H:%M:%SZ", &utc);
	}
	size_t group_count = 0, rule_count = 0;
	dns_match_stats(&group_count, &rule_count);
	unsigned long long memory_rss = _geosite_process_rss_bytes();
	const char *algo = geosite_updater.diff_algo == GEOSITE_DIFF_CRC32 ? "crc32" :
					   geosite_updater.diff_algo == GEOSITE_DIFF_MD5   ? "md5" : "mtime";
	size_t buf_size = 4 * DNS_MAX_PATH + 512;
	char *buf = malloc(buf_size);
	if (!buf)
		return NULL;
	char path[2 * DNS_MAX_PATH], url[2 * DNS_MAX_PATH], time_str[32];
	_geosite_json_str(src_file, path, sizeof(path));
	_geosite_json_str(src_url, url, sizeof(url));
	_geosite_json_str(modified, time_str, sizeof(time_str));
	size_t offset = 0;
	int n = snprintf(buf, buf_size,
		"{\"configured\":true,\"path\":\"%s\",\"is_url\":%d,\"modified\":\"%s\",\"size\":%llu,"
		"\"group_count\":%zu,\"rule_count\":%zu,\"total_groups\":%zu,\"total_rules\":%zu,"
		"\"memory_rss\":%llu,\"diff_algo\":\"%s\"",
		path, is_url, time_str, size, group_count, rule_count,
		total_groups, total_rules, memory_rss, algo);
	if (n < 0 || (size_t)n >= buf_size) {
		free(buf);
		return NULL;
	}
	offset = (size_t)n;
	if (is_url) {
		n = snprintf(buf + offset, buf_size - offset, ",\"url\":\"%s\"", url);
		if (n < 0 || (size_t)n >= buf_size - offset) {
			free(buf);
			return NULL;
		}
		offset += (size_t)n;
	}
	n = snprintf(buf + offset, buf_size - offset, "}");
	if (n < 0 || (size_t)n >= buf_size - offset) {
		free(buf);
		return NULL;
	}
	return buf;
}
void geosite_db_shutdown(void)
{
	pthread_mutex_lock(&binary_db.mutex);
	binary_db.stop = 1;
	int started = binary_db.started;
	pthread_cond_broadcast(&binary_db.wake);
	pthread_mutex_unlock(&binary_db.mutex);
	if (started)
		pthread_join(binary_db.worker, NULL);
	pthread_mutex_lock(&binary_db.mutex);
	binary_db.configured = binary_db.ready = binary_db.started = binary_db.pending = binary_db.busy = 0;
	binary_db.request_gen = binary_db.handled_gen = 0;
	binary_db.last_result = 0;
	binary_db.force = 0;
	binary_db.last_check = 0;
	binary_db.total_groups = binary_db.total_rules = 0;
	binary_db.content_hash[0] = 0;
	memset(&binary_db.source, 0, sizeof(binary_db.source));
	binary_db.stop = 0;
	pthread_mutex_unlock(&binary_db.mutex);
}
