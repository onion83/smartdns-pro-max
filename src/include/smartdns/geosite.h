#ifndef GEOSITE_H
#define GEOSITE_H
#include <stddef.h>
#include <stdint.h>
#if defined(_WIN32) && !defined(GEOSITE_STATIC)
#if defined(GEOSITE_BUILDING_LIBRARY)
#define GS_API __declspec(dllexport)
#else
#define GS_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define GS_API __attribute__((visibility("default")))
#else
#define GS_API
#endif
#if defined(_WIN32)
#define GS_CALL __cdecl
#else
#define GS_CALL
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef struct gs_db gs_db;
typedef struct gs_snapshot gs_snapshot;
typedef struct gs_selector gs_selector;
typedef enum { GS_KEYWORD = 0, GS_REGEXP = 1, GS_DOMAIN = 2, GS_FULL = 3, GS_ALL = 4 } gs_type;
typedef struct {
    char message[256];
} gs_error;
/* Callbacks run synchronously with snapshot-owned names. Nonzero stops search. */
typedef int(GS_CALL *gs_match_fn)(const char *group, unsigned type_mask, void *context);
/* File paths are UTF-8; all allocated objects must be released by this library. */
GS_API gs_db *GS_CALL gs_open(const char *path, gs_error *error);
/* Load only named categories. Selectors may be tag or tag@attribute; the loader
 * retains whole selected categories so attribute validation remains exact.
 * Unselected category rule payloads are skipped without decoding. The full
 * file still has to be read to locate protobuf group boundaries. */
GS_API gs_db *GS_CALL gs_open_selected(const char *path, const char *const *selectors,
                                       size_t selector_count, gs_error *error);
GS_API int GS_CALL gs_reload(gs_db *db, const char *path, gs_error *error);
GS_API gs_snapshot *GS_CALL gs_acquire(gs_db *db);
GS_API void GS_CALL gs_release(gs_snapshot *snapshot);
GS_API uint64_t GS_CALL gs_generation(const gs_snapshot *snapshot);
GS_API size_t GS_CALL gs_group_count(const gs_snapshot *snapshot);
GS_API size_t GS_CALL gs_rule_count(const gs_snapshot *snapshot);
GS_API const char *GS_CALL gs_group_name(const gs_snapshot *snapshot, size_t index);
/* selector NULL searches all groups; otherwise tag or tag@attribute.
 * Returns number of groups delivered, or -1 on error (no callbacks on error).
 * type is explicit: GS_KEYWORD for keyword-only, GS_ALL for category membership. */
GS_API int GS_CALL gs_search(const gs_snapshot *snapshot, gs_type type, const char *domain,
                             const char *selector, gs_match_fn callback, void *context,
                             gs_error *error);
/* Compile category membership once for repeated DNS queries. The selector owns
 * a snapshot reference and survives reload/close. Match is thread-safe and returns
 * 1 (member), 0 (not a member), or -1 (invalid DNS name/regex resource failure).
 * Only tag or tag@attribute is accepted; use GS_ALL semantics for stored types.
 * Release all selectors before unloading the library. */
GS_API gs_selector *GS_CALL gs_selector_compile(gs_snapshot *snapshot, const char *selector,
                                                gs_error *error);
GS_API int GS_CALL gs_selector_match(const gs_selector *selector, const char *domain,
                                     gs_error *error);
GS_API void GS_CALL gs_selector_free(gs_selector *selector);
/* Read-only rule inspection. The view itself is valid only during the callback;
 * strings/attributes remain valid while the snapshot is pinned. */
typedef struct {
    const char *group;
    gs_type type;
    const char *value;
    const char *const *attributes;
    size_t attribute_count;
} gs_rule_view;
typedef int(GS_CALL *gs_rule_fn)(const gs_rule_view *rule, void *context);
/* selector is NULL, tag, or tag@attribute. Nonzero callback return stops iteration.
 * Returns delivered rule count, or -1 for invalid arguments/selector. */
GS_API int GS_CALL gs_visit_rules(const gs_snapshot *snapshot, const char *selector,
                                  gs_rule_fn callback, void *context, gs_error *error);
/* Search stored rule text: GS_KEYWORD (ASCII-insensitive substring) or GS_REGEXP
 * (PCRE2). Unlike gs_search, QUERY is an expression, not a DNS name.
 * Returns delivered matching rule count or -1. Runtime regex errors may follow
 * partial callbacks. A nonzero visitor return stops further matching. */
GS_API int GS_CALL gs_search_rules(const gs_snapshot *snapshot, gs_type type, const char *query,
                                   const char *selector, gs_rule_fn callback, void *context,
                                   gs_error *error);
/* Before close: stop new db operations and wait for all running db operations.
 * Held snapshots survive db close, but must be released before unloading the library. */
GS_API void GS_CALL gs_close(gs_db *db);
#ifdef __cplusplus
}
#endif
#endif
