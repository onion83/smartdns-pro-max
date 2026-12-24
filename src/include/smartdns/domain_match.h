#ifndef SMARTDNS_DOMAIN_MATCH_H
#define SMARTDNS_DOMAIN_MATCH_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Internal policy namespace: never a DNS name, never expanded into DAT rules. */
enum dns_match_kind { DNS_MATCH_NONE, DNS_MATCH_GEOSITE, DNS_MATCH_KEYWORD, DNS_MATCH_REGEXP };
struct dns_match_runtime;
int dns_match_is_expression(const char *pattern);
int dns_match_register(const char *pattern, char *marker, size_t size);
int dns_match_key(const char *marker, unsigned char *key, size_t size);
unsigned dns_match_key_id(const unsigned char *key, size_t size);
int dns_match_kind(unsigned id);
const char *dns_match_pattern(unsigned id);
int dns_match_test(unsigned id, const char *domain, const struct dns_match_runtime *runtime);
struct dns_match_runtime *dns_match_acquire(void);
struct dns_match_runtime *dns_match_retain(struct dns_match_runtime *runtime);
void dns_match_release(struct dns_match_runtime *runtime);
/* Single writer prepares and publishes. Candidate owns a complete validated generation. */
struct dns_match_runtime *dns_match_prepare(const char *path);
void dns_match_publish(struct dns_match_runtime *candidate);
/* Hold only across cache insert/replace, never callbacks or DNS work. */
int dns_match_cache_begin(const struct dns_match_runtime *runtime);
void dns_match_cache_end(void);
int dns_match_cache_allowed(const struct dns_match_runtime *runtime);
void dns_match_finalize(void);
int dns_match_needs_database(void);
/* Counts of groups and rules loaded in the current selective-generation snapshot. */
void dns_match_stats(size_t *group_count, size_t *rule_count);
void dns_match_destroy(void);
#ifdef __cplusplus
}
#endif
#endif
