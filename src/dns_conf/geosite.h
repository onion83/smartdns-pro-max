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

#ifndef _DNS_CONF_GEOSITE_H_
#define _DNS_CONF_GEOSITE_H_

#include "smartdns/dns_conf.h"

#ifdef __cplusplus
extern "C" {
#endif /*__cplusplus */

#define GEOSITE_DEFAULT_UPDATE_INTERVAL 300

/* Maximum cached domains per geosite-dat (for reload diff) */
#define GEOSITE_MAX_CACHED_DOMAINS 1048576

/* Diff algorithms for detecting file changes */
enum geosite_diff_algo {
	GEOSITE_DIFF_MTIME = 0,
	GEOSITE_DIFF_CRC32,
	GEOSITE_DIFF_MD5,
};

/* geosite-updater configuration */
struct geosite_updater_config {
	int default_interval;                     /* default update interval (seconds) */
	enum geosite_diff_algo diff_algo;         /* file change detection algorithm */
	int use_etag;                             /* 1 = use HTTP ETag for URL updates */
	char user_agent[256];                     /* HTTP User-Agent for downloads */
	char data_dir[DNS_MAX_PATH];              /* directory for URL-downloaded files */
	int http_timeout;                         /* HTTP download timeout in seconds */
	int http_retry;                           /* HTTP download retry count */
	int http_retry_interval;                  /* seconds to wait between retries (default 3) */
};

/* Cached domain list for reload diff */
struct geosite_domain_cache {
	char **domains;  /* array of domain strings */
	int count;       /* number of cached domains */
};

struct geosite_dat {
	struct hlist_node node;             /* for hash table */
	struct list_head dat_list;          /* for linking in geosite_set */
	char name[DNS_MAX_CNAME_LEN];      /* geosite name, e.g., "google", "tencent" */
	char file[DNS_MAX_PATH];           /* local file path */
	char url[DNS_MAX_PATH];            /* original URL (only if is_url == 1) */
	int update_interval;               /* update check interval in seconds, 0 means no auto check */
	unsigned int last_check;           /* last update-check timestamp (interval gate, both URL and local) */
	unsigned int last_update;           /* URL: last download time; local: file mtime/hash baseline */
	atomic_t refcnt;                   /* reference count */
	int is_url;                        /* 1 if source is a URL */
	atomic32_t generation;             /* successful content publication counter */
	int need_update;                   /* flag indicating update is needed */
	int downloading;                   /* 1 if download is in progress */
	char etag[128];                    /* last HTTP ETag for URL sources */
	char file_hash[33];                /* CRC32 (8 hex) or MD5 (32 hex) hash */
	struct geosite_domain_cache old_domains; /* cached domains before last update */
	struct geosite_domain_cache new_domains; /* pre-loaded domains from current file (for reload diff) */
};

/* Saved domain-rules for reload on geosite data update */
struct geosite_domain_rule_entry {
	struct list_head list;
	char set_name[DNS_MAX_CNAME_LEN];  /* domain-set/geosite-set name */
	char rule_group[DNS_MAX_CONF_CNAME_LEN]; /* group where rules should be stored */
	int argc;
	char **argv;                       /* saved argv for _config_domain_rules replay */
};

struct geosite_set {
	struct hlist_node node;
	char name[DNS_MAX_CNAME_LEN];      /* set name, e.g., "test", "block" */
	struct list_head dat_list;          /* list of geosite_dat references */
};

struct geosite_dat_table {
	DECLARE_HASHTABLE(dats, 4);
};

struct geosite_set_table {
	DECLARE_HASHTABLE(sets, 4);
};

extern struct geosite_dat_table geosite_dat_table;
extern struct geosite_set_table geosite_set_table;

/* Initialize/destroy tables */
void geosite_dat_table_init(void);
void geosite_dat_table_destroy(void);
void geosite_set_table_init(void);
void geosite_set_table_destroy(void);

/* Config parser for geosite-dat directive */
int _config_geosite_dat(void *data, int argc, char *argv[]);

/* Config parser for geosite-set directive */
int _config_geosite_set(void *data, int argc, char *argv[]);

/* Config parser for geosite-updater directive */
int _config_geosite_updater(void *data, int argc, char *argv[]);

/* Get the global geosite updater config */
const struct geosite_updater_config *geosite_get_updater_config(void);

/* Resolve a geosite dat relative file path to absolute path.
 * Uses the same logic as internal config parser:
 *   - Absolute path (/xxx): returned as-is
 *   - Relative path (./ or ../): resolved relative to data_dir
 *   - Bare filename: resolved relative to data_dir
 * Returns NULL on error, 'resolved_path' on success. */
const char *geosite_resolve_dat_path(const char *file, char *resolved_path, size_t path_len);

/* Domain iteration callback for geosite */
typedef int (*geosite_domain_cb)(const char *domain, void *priv);

/* Iterate domains in a geosite-set */
int geosite_set_foreach_domain(const char *set_name, geosite_domain_cb callback, void *priv);

/* Iterate domains in a single geosite-dat */
int geosite_dat_foreach_domain(const char *dat_name, geosite_domain_cb callback, void *priv);

/* Check geosite data sources for updates (interval-gated, non-blocking for
 * URL sources; local file changes reload synchronously). Called every 5
 * seconds from the server main loop. */
int geosite_check_and_download(void);

/* Mark a geosite-dat as updated (file content changed externally, e.g. saved
 * via the WebUI) and reload domain rules immediately.
 * Returns 0 on success, -1 if the dat is not found. */
int geosite_dat_mark_updated(const char *name);

/* Synchronously download URL-based geosite-dat files that have no cached copy.
 * Sources whose target file already exists are used as-is (no network access);
 * rules are reloaded afterwards. Blocks while a real download runs.
 * Used by --check-domain-rule. */
int geosite_download_url_files_sync(void);

/* Print one progress line per source to stdout during the synchronous
 * download, so a slow fetch is distinguishable from a hang. Off by default. */
void geosite_sync_set_progress(int enable);

/* Same as geosite_download_url_files_sync() but clears all ETags first
 * to force full re-download (bypasses 304 Not Modified). */
int geosite_download_url_files_sync_force(void);

/* Synchronously download a single URL-based geosite-dat file by name.
 * If force is non-zero, clears the ETag for that entry first.
 * Returns 0 on success, -1 if not found or not a URL source. */
int geosite_download_single_url_file_sync(const char *name, int force);

int _config_geosite_db(void *data, int argc, char *argv[]);
int geosite_db_start(void);
void geosite_db_tick(void);
void geosite_db_live_start(void);
void geosite_db_shutdown(void);
/* Status JSON for the WebUI (malloc'd, caller frees); "null" when not configured.
 * Group/rule counts come from the active selective runtime, never a full load. */
char *geosite_db_info_to_json(void);
/* Synchronously check the binary DB with the geosite-updater diff algorithm.
 * Returns 1 when a new selective generation was published, 0 when unchanged,
 * -1 on error (details via geosite_last_error()). */
int geosite_db_update_sync(int force);

int geosite_validate_file(const char *path, int allow_empty);
int geosite_replace_file(const char *name, const char *candidate, int allow_empty);
/* Copy and clear the most recent commit error. */
void geosite_last_error(char *buf, size_t len);

/* Reload geosite rules into ART tree (called on main thread after download completes) */
int geosite_reload_rules(void);

/* Whether domain-rules are being replayed for a geosite candidate reload */
int geosite_is_replaying(void);

/* Get the eventfd for async download notification */
int geosite_get_download_event_fd(void);

/* Initialize async download eventfd */
int geosite_download_event_init(void);

/* Destroy async download eventfd */
void geosite_download_event_destroy(void);
void geosite_download_event_start(void);

/* Get geosite feature build version string, e.g. "geosite(260403-1322)" */
const char *geosite_build_version(void);

/* Log geosite configuration summary (call after tlog_init) */
void geosite_log_config_summary(void);

/* Get geosite dat by name */
struct geosite_dat *geosite_dat_get(const char *name);

/* Put back geosite dat reference */
void geosite_dat_put(struct geosite_dat *dat);

/* Save domain-rules argv for reload when geosite data changes */
void geosite_save_domain_rule(const char *set_name, int argc, char *argv[]);

/* Build a JSON array of all geosite-dat entries.
 * Returns a malloc'd JSON string that the caller must free, or NULL on error.
 * Format: [{"name":"xxx","path":"/abs/path","url":"https://...","is_url":1}, ...] */
char *geosite_dat_list_to_json(void);

#ifdef __cplusplus
}
#endif /*__cplusplus */
#endif // !_DNS_CONF_GEOSITE_H_
