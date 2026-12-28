#define _GNU_SOURCE
#include "smartdns/domain_match.h"
#include "smartdns/geosite.h"
#include "dns_conf_group.h"
#include "smartdns/dns_cache.h"
#include "smartdns/tlog.h"
#include <dlfcn.h>
#include <pthread.h>
#include <regex.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define MATCH_MAX 4096
#define PATTERN_MAX 1024
#define MARKER "@domain-match:"
struct matcher {
	char *pattern;
	char *tags_storage;
	char **tags;
	size_t tag_count;
	int kind, active;
	regex_t regex;
};
static struct matcher matchers[MATCH_MAX];
static unsigned count;
struct geosite_api {
	void *handle;
	gs_db *(*open_selected)(const char *, const char *const *, size_t, gs_error *);
	void (*close)(gs_db *);
	gs_snapshot *(*acquire)(gs_db *);
	void (*release)(gs_snapshot *);
	gs_selector *(*compile)(gs_snapshot *, const char *, gs_error *);
	int (*match)(const gs_selector *, const char *, gs_error *);
	void (*free_selector)(gs_selector *);
	size_t (*group_count)(const gs_snapshot *);
	size_t (*rule_count)(const gs_snapshot *);
};
static struct geosite_api api;
struct dns_match_runtime {
	atomic_uint refs;
	gs_db *db;
	size_t group_count;
	size_t rule_count;
	unsigned selector_count;
	struct {
		gs_selector **items;
		size_t count;
	} *selectors;
};
static pthread_rwlock_t runtime_lock = PTHREAD_RWLOCK_INITIALIZER;
static struct dns_match_runtime *current;
static uint64_t current_policy_gen;
static unsigned flush_pending;
static atomic_uint live;
int dns_match_is_expression(const char *s)
{
	return s && (!strncmp(s, "keyword:", 8) || !strncmp(s, "regexp:", 7) || !strncmp(s, "geosite-db:", 11));
}
int dns_match_register(const char *pattern, char *marker, size_t size)
{
	if (!dns_match_is_expression(pattern) || strlen(pattern) > PATTERN_MAX)
		return -1;
	unsigned i;
	for (i = 0; i < count; i++)
		if (!strcmp(pattern, matchers[i].pattern))
			break;
	if (i == count) {
		if (count == MATCH_MAX)
			return -1;
		int kind = !strncmp(pattern, "keyword:", 8)  ? DNS_MATCH_KEYWORD
				   : !strncmp(pattern, "regexp:", 7) ? DNS_MATCH_REGEXP
													 : DNS_MATCH_GEOSITE;
		const char *text = strchr(pattern, ':') + 1;
		if (!*text)
			return -1;
		for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
			if (*p <= 32 || *p >= 127 || *p == '/' || *p == ':' || (*p == '\\' && p[1] >= '0' && p[1] <= '9'))
				return -1;
			if (kind == DNS_MATCH_KEYWORD && !((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
											   (*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '_'))
				return -1;
		}
		char *copy = strdup(pattern);
		if (!copy)
			return -1;
		char *tags_storage = NULL;
		char **tags = NULL;
		size_t tag_count = 0;
		if (kind == DNS_MATCH_GEOSITE) {
			tag_count = 1;
			for (const char *p = text; *p; p++)
				if (*p == ',')
					tag_count++;
			tags_storage = strdup(text);
			tags = calloc(tag_count, sizeof(*tags));
			if (!tags_storage || !tags) {
				free(tags_storage);
				free(tags);
				free(copy);
				return -1;
			}
			char *next = tags_storage;
			for (size_t j = 0; j < tag_count; j++) {
				tags[j] = next;
				char *comma = strchr(next, ',');
				if (comma) {
					*comma = 0;
					next = comma + 1;
				}
				if (!*tags[j]) {
					free(tags_storage);
					free(tags);
					free(copy);
					return -1;
				}
			}
		}
		if (kind == DNS_MATCH_REGEXP) {
			int err = regcomp(&matchers[i].regex, text, REG_EXTENDED | REG_ICASE | REG_NOSUB);
			if (err) {
				char error[256];
				regerror(err, &matchers[i].regex, error, sizeof(error));
				tlog(TLOG_ERROR, "domain-rules: invalid regexp: %s", error);
				free(copy);
				return -1;
			}
		}
		matchers[i].pattern = copy;
		matchers[i].tags_storage = tags_storage;
		matchers[i].tags = tags;
		matchers[i].tag_count = tag_count;
		matchers[i].kind = kind;
		count++;
	}
	int n = snprintf(marker, size, MARKER "%u", i + 1);
	return n < 0 || (size_t)n >= size ? -1 : 0;
}
int dns_match_key(const char *marker, unsigned char *key, size_t size)
{
	if (strncmp(marker, MARKER, sizeof(MARKER) - 1))
		return 0;
	char *end;
	unsigned long id = strtoul(marker + sizeof(MARKER) - 1, &end, 10);
	if (*end || !id || id > count || size < 5)
		return -1;
	key[0] = 0;
	for (unsigned i = 0; i < 4; i++)
		key[1 + i] = (unsigned char)(id >> (24 - i * 8));
	return 5;
}
unsigned dns_match_key_id(const unsigned char *key, size_t size)
{
	if (!key || size != 5 || key[0])
		return 0;
	unsigned id = 0;
	for (unsigned i = 1; i < 5; i++)
		id = (id << 8) | key[i];
	return id <= count ? id : 0;
}
int dns_match_kind(unsigned id)
{
	return id && id <= count ? matchers[id - 1].kind : DNS_MATCH_NONE;
}
const char *dns_match_pattern(unsigned id)
{
	return id && id <= count ? matchers[id - 1].pattern : "";
}
static int mark_active(void *unused, const unsigned char *key, uint32_t size, void *value)
{
	(void)unused;
	struct dns_domain_rule *leaf = value;
	unsigned id = dns_match_key_id(key, size);
	if (id && leaf) {
		for (unsigned i = 0; i < leaf->capacity; i++)
			if (leaf->rules[i]) {
				matchers[id - 1].active = 1;
				break;
			}
	}
	return 0;
}
void dns_match_finalize(void)
{
	struct dns_conf_group *group;
	unsigned long bucket;
	for (unsigned i = 0; i < count; i++)
		matchers[i].active = 0;
	hash_for_each(dns_conf_rule.group, bucket, group, node)
	{
		const unsigned char prefix = 0;
		art_iter_prefix(&group->domain_rule.tree, &prefix, 1, mark_active, NULL);
	}
}
int dns_match_needs_database(void)
{
	for (unsigned i = 0; i < count; i++)
		if (matchers[i].active && matchers[i].kind == DNS_MATCH_GEOSITE)
			return 1;
	return 0;
}
int dns_match_test(unsigned id, const char *domain, const struct dns_match_runtime *runtime)
{
	if (!id || id > count || !domain)
		return -1;
	if (!*domain || !strcmp(domain, "."))
		return 0;
	const struct matcher *m = &matchers[id - 1];
	if (m->kind == DNS_MATCH_GEOSITE) {
		if (!runtime || id > runtime->selector_count || !runtime->selectors[id - 1].items)
			return -1;
		for (size_t j = 0; j < runtime->selectors[id - 1].count; j++) {
			gs_error error;
			int result = api.match(runtime->selectors[id - 1].items[j], domain, &error);
			if (result < 0) {
				tlog(TLOG_ERROR, "geosite-db matching failed: %s", error.message);
				return -1;
			}
			if (result)
				return 1;
		}
		return 0;
	}
	if (m->kind == DNS_MATCH_KEYWORD) {
		const unsigned char *needle = (const unsigned char *)m->pattern + 8;
		for (const unsigned char *start = (const unsigned char *)domain; *start; start++) {
			const unsigned char *a = start, *b = needle;
			while (*a && *b) {
				unsigned char x = *a++, y = *b++;
				if (x >= 'A' && x <= 'Z')
					x += 'a' - 'A';
				if (y >= 'A' && y <= 'Z')
					y += 'a' - 'A';
				if (x != y)
					break;
				if (!*b)
					return 1;
			}
		}
		return 0;
	}
	int rc = regexec(&m->regex, domain, 0, NULL, 0);
	return rc == 0 ? 1 : rc == REG_NOMATCH ? 0 : -1;
}
static int load_api(void)
{
#ifdef GEOSITE_LINK_STATIC
	if (api.open_selected)
		return 0;
	api.open_selected = gs_open_selected;
	api.close = gs_close;
	api.acquire = gs_acquire;
	api.release = gs_release;
	api.compile = gs_selector_compile;
	api.match = gs_selector_match;
	api.free_selector = gs_selector_free;
	api.group_count = gs_group_count;
	api.rule_count = gs_rule_count;
	return 0;
#else
	if (api.handle)
		return 0;
	char path[4096];
	/* Deliberately do not load an arbitrary library from the working directory. */
	ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 32);
	if (n > 0) {
		path[n] = 0;
		char *slash = strrchr(path, '/');
		if (slash) {
			strcpy(slash + 1, "libgeosite.so");
			api.handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
		}
	}
	if (!api.handle)
		api.handle = dlopen("libgeosite.so", RTLD_NOW | RTLD_LOCAL);
	if (!api.handle) {
		tlog(TLOG_ERROR, "geosite-db: cannot load libgeosite: %s", dlerror());
		return -1;
	}
#define LOAD(field, symbol)                                                                                            \
	do {                                                                                                               \
		*(void **)(&api.field) = dlsym(api.handle, symbol);                                                            \
		if (!api.field)                                                                                                \
			goto fail;                                                                                                 \
	} while (0)
	LOAD(open_selected, "gs_open_selected");
	LOAD(close, "gs_close");
	LOAD(acquire, "gs_acquire");
	LOAD(release, "gs_release");
	LOAD(compile, "gs_selector_compile");
	LOAD(match, "gs_selector_match");
	LOAD(free_selector, "gs_selector_free");
	LOAD(group_count, "gs_group_count");
	LOAD(rule_count, "gs_rule_count");
#undef LOAD
	return 0;
fail:
	tlog(TLOG_ERROR, "geosite-db: incompatible libgeosite: %s", dlerror());
	dlclose(api.handle);
	memset(&api, 0, sizeof(api));
	return -1;
#endif
}
struct dns_match_runtime *dns_match_acquire_gen(uint64_t *policy_gen_out)
{
	pthread_rwlock_rdlock(&runtime_lock);
	struct dns_match_runtime *r = current;
	if (policy_gen_out)
		*policy_gen_out = current_policy_gen;
	if (r)
		atomic_fetch_add_explicit(&r->refs, 1, memory_order_relaxed);
	pthread_rwlock_unlock(&runtime_lock);
	return r;
}
struct dns_match_runtime *dns_match_acquire(void)
{
	return dns_match_acquire_gen(NULL);
}
struct dns_match_runtime *dns_match_retain(struct dns_match_runtime *runtime)
{
	/* The caller already owns a reference, so no reclamation window exists. */
	if (runtime)
		atomic_fetch_add_explicit(&runtime->refs, 1, memory_order_relaxed);
	return runtime;
}
void dns_match_release(struct dns_match_runtime *r)
{
	if (!r || atomic_fetch_sub_explicit(&r->refs, 1, memory_order_acq_rel) != 1)
		return;
	if (r->selectors) {
		for (unsigned i = 0; i < r->selector_count; i++) {
			for (size_t j = 0; j < r->selectors[i].count; j++)
				api.free_selector(r->selectors[i].items[j]);
			free(r->selectors[i].items);
		}
		free(r->selectors);
	}
	if (r->db)
		api.close(r->db);
	free(r);
	atomic_fetch_sub_explicit(&live, 1, memory_order_release);
}
struct dns_match_runtime *dns_match_prepare(const char *path)
{
	if (load_api()) {
		tlog(TLOG_ERROR, "geosite-db: preparation refused (library unavailable or four retained generations)");
		return NULL;
	}
	unsigned cur_live = atomic_load_explicit(&live, memory_order_acquire);
	for (;;) {
		if (cur_live >= 4) {
			tlog(TLOG_ERROR, "geosite-db: preparation refused (library unavailable or four retained generations)");
			return NULL;
		}
		if (atomic_compare_exchange_weak_explicit(&live, &cur_live, cur_live + 1, memory_order_acq_rel,
												  memory_order_acquire))
			break;
	}
	struct dns_match_runtime *r = calloc(1, sizeof(*r));
	if (!r) {
		atomic_fetch_sub_explicit(&live, 1, memory_order_release);
		return NULL;
	}
	atomic_init(&r->refs, 1);
	gs_error error;
	unsigned selector_count = count;
	size_t selected_count = 0;
	for (unsigned i = 0; i < selector_count; i++)
		if (matchers[i].active && matchers[i].kind == DNS_MATCH_GEOSITE)
			selected_count += matchers[i].tag_count;
	if (selected_count > 100000) {
		tlog(TLOG_ERROR, "geosite-db: too many category selectors");
		dns_match_release(r);
		return NULL;
	}
	const char **selected = calloc(selected_count ? selected_count : 1, sizeof(*selected));
	if (!selected) {
		dns_match_release(r);
		return NULL;
	}
	size_t next = 0;
	for (unsigned i = 0; i < selector_count; i++)
		if (matchers[i].active && matchers[i].kind == DNS_MATCH_GEOSITE)
			for (size_t j = 0; j < matchers[i].tag_count; j++)
				selected[next++] = matchers[i].tags[j];
	r->db = api.open_selected(path, selected, selected_count, &error);
	free(selected);
	if (!r->db) {
		tlog(TLOG_ERROR, "geosite-db: %s", error.message);
		dns_match_release(r);
		return NULL;
	}
	r->selectors = calloc(selector_count ? selector_count : 1, sizeof(*r->selectors));
	if (!r->selectors) {
		dns_match_release(r);
		return NULL;
	}
	r->selector_count = selector_count;
	gs_snapshot *s = api.acquire(r->db);
	r->group_count = api.group_count(s);
	r->rule_count = api.rule_count(s);
	for (unsigned i = 0; i < selector_count; i++) {
		if (!matchers[i].active || matchers[i].kind != DNS_MATCH_GEOSITE)
			continue;
		r->selectors[i].items = calloc(matchers[i].tag_count, sizeof(*r->selectors[i].items));
		if (!r->selectors[i].items) {
			api.release(s);
			dns_match_release(r);
			return NULL;
		}
		for (size_t j = 0; j < matchers[i].tag_count; j++) {
			r->selectors[i].items[j] = api.compile(s, matchers[i].tags[j], &error);
			if (!r->selectors[i].items[j]) {
				tlog(TLOG_ERROR, "geosite-db selector %s: %s", matchers[i].tags[j], error.message);
				api.release(s);
				dns_match_release(r);
				return NULL;
			}
			r->selectors[i].count++;
		}
	}
	api.release(s);
	return r;
}
uint64_t dns_match_policy_gen(void)
{
	pthread_rwlock_rdlock(&runtime_lock);
	uint64_t gen = current_policy_gen;
	pthread_rwlock_unlock(&runtime_lock);
	return gen;
}
void dns_match_policy_begin_flush(void)
{
	pthread_rwlock_wrlock(&runtime_lock);
	current_policy_gen++;
	flush_pending++;
	pthread_rwlock_unlock(&runtime_lock);
}
void dns_match_policy_end_flush(void)
{
	pthread_rwlock_wrlock(&runtime_lock);
	if (flush_pending > 0)
		flush_pending--;
	pthread_rwlock_unlock(&runtime_lock);
}
int dns_match_cache_begin_gen(const struct dns_match_runtime *runtime, uint64_t policy_gen)
{
	pthread_rwlock_rdlock(&runtime_lock);
	if (runtime != current || policy_gen != current_policy_gen || flush_pending > 0) {
		pthread_rwlock_unlock(&runtime_lock);
		return 0;
	}
	return 1;
}
int dns_match_cache_begin(const struct dns_match_runtime *runtime)
{
	pthread_rwlock_rdlock(&runtime_lock);
	if (runtime != current || flush_pending > 0) {
		pthread_rwlock_unlock(&runtime_lock);
		return 0;
	}
	return 1;
}
void dns_match_cache_end(void)
{
	pthread_rwlock_unlock(&runtime_lock);
}
int dns_match_cache_allowed_gen(const struct dns_match_runtime *runtime, uint64_t policy_gen)
{
	int allowed = dns_match_cache_begin_gen(runtime, policy_gen);
	if (allowed)
		dns_match_cache_end();
	return allowed;
}
int dns_match_cache_allowed(const struct dns_match_runtime *runtime)
{
	int allowed = dns_match_cache_begin(runtime);
	if (allowed)
		dns_match_cache_end();
	return allowed;
}
void dns_match_publish(struct dns_match_runtime *candidate)
{
	pthread_rwlock_wrlock(&runtime_lock);
	struct dns_match_runtime *old = current;
	current = candidate;
	current_policy_gen++;
	if (candidate)
		flush_pending++;
	pthread_rwlock_unlock(&runtime_lock);
	if (candidate) {
		/* While flushing, new requests bypass cache. Old-generation writes
		 * cannot race this flush: writes hold the short runtime read lock. */
		dns_cache_flush();
		pthread_rwlock_wrlock(&runtime_lock);
		if (flush_pending > 0)
			flush_pending--;
		pthread_rwlock_unlock(&runtime_lock);
	}
	dns_match_release(old);
}
void dns_match_stats(size_t *group_count, size_t *rule_count)
{
	if (group_count)
		*group_count = 0;
	if (rule_count)
		*rule_count = 0;
	struct dns_match_runtime *r = dns_match_acquire();
	if (!r)
		return;
	if (group_count)
		*group_count = r->group_count;
	if (rule_count)
		*rule_count = r->rule_count;
	dns_match_release(r);
}
void dns_match_destroy(void)
{
	dns_match_publish(NULL);
	/* Configuration teardown follows request shutdown. Never unload pinned code. */
	if (atomic_load_explicit(&live, memory_order_acquire)) {
		tlog(TLOG_ERROR, "geosite-db: runtime still pinned at teardown; retaining library and selectors");
		return;
	}
	#ifndef GEOSITE_LINK_STATIC
	if (api.handle)
		dlclose(api.handle);
	#endif
	memset(&api, 0, sizeof(api));
	for (unsigned i = 0; i < count; i++) {
		if (matchers[i].kind == DNS_MATCH_REGEXP)
			regfree(&matchers[i].regex);
		free(matchers[i].tags);
		free(matchers[i].tags_storage);
		free(matchers[i].pattern);
	}
	memset(matchers, 0, sizeof(matchers));
	count = 0;
}
