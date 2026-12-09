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
 *
 */

#ifndef _DNS_SERVER_RULE_TRACE_H_
#define _DNS_SERVER_RULE_TRACE_H_

#include "smartdns/dns_conf.h"
#include "smartdns/lib/atomic.h"

#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif /*__cplusplus */

struct dns_request;

#define RULE_TRACE_MAX_SERVERS DNS_MAX_CHECK_SERVERS

/* One upstream server reply observed while the traced query ran. Collected
 * from the client resolve callback so a traced query can populate
 * chain->query_results the same way the synchronous check path does. */
struct rule_trace_server_result {
	char server[DNS_SERVER_INFO_STR_LEN];  /* "udp://223.5.5.5", same format as chain->servers */
	int rcode;                             /* DNS rcode, -1 = error/timeout */
	char cname[DNS_MAX_CNAME_LEN];
	char ips[DNS_MAX_QUERY_RESULT_IPS_STR]; /* comma-separated IP addresses */
	int ip_count;
	unsigned int ttl;
	unsigned int ping_ms;                  /* 0: per-server RTT is not observable in the async path */
	char rdata[DNS_MAX_QUERY_RESULT_IPS_STR];
};

/* Ordered record of the rule actions that fired for one traced request.
 * Owned by whoever created it; requests hold a reference while attached.
 * Events may be appended from several threads (client callbacks, response
 * processing), so appends are serialized with a mutex. */
struct rule_trace {
	atomic_t refcnt;
	unsigned int id;
	pthread_mutex_t lock;
	int event_count;
	int last_main;   /* index of the current main-path event, -1 = none */
	int last_answer; /* index of the latest answer event, -1 = none */
	struct rule_trace_event_info events[RULE_TRACE_MAX_EVENTS];
	int server_result_count;
	struct rule_trace_server_result server_results[RULE_TRACE_MAX_SERVERS];
};

struct rule_trace *rule_trace_new(void);
struct rule_trace *rule_trace_get(struct rule_trace *trace);
void rule_trace_put(struct rule_trace *trace);

/* Append one event to a trace. Identical (stage, action, detail) events are
 * recorded only once, so noisy call sites (e.g. per-RR TTL computation) are
 * safe to instrument. Safe to call with a NULL trace. `role` and `parent` are
 * derived centrally from the stage/action pair, so call sites stay simple. */
void rule_trace_add_event(struct rule_trace *trace, const char *stage, const char *action, const char *rule_name,
						  const char *matched, int terminate, const char *fmt, ...)
	__attribute__((format(printf, 7, 8)));

/* Append one event to the trace attached to a request. No-op (a single NULL
 * check) for untraced requests, which is every production request. The rule
 * name is taken from the request's primary matched NAME rule. */
void rule_trace_add(struct dns_request *request, const char *stage, const char *action, int terminate,
					const char *fmt, ...) __attribute__((format(printf, 5, 6)));

/* Append one upstream-exchange event. `state` is an enum
 * rule_trace_server_state; renderers use it to tell answered/error/timeout
 * apart without parsing the detail string. */
void rule_trace_add_server(struct dns_request *request, int state, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));

/* Record an ipset/nftset post action. Repeated calls for the same set merge
 * their IPs into one event ("<set> += ip1, ip2, ...") instead of emitting one
 * event per answer record. Safe to call with a NULL trace. */
void rule_trace_add_set(struct dns_request *request, const char *action, const char *set_name, const char *ip);

/* Record the "match" event summarizing which rule actions the domain rule
 * walk collected for this request. Call once, right after the walk. */
void rule_trace_match_summary(struct dns_request *request);

/* Record one upstream server reply for a traced query. Replies are keyed by
 * the server string: a second reply from the same server is ignored, unless
 * the stored record is an error and the new one succeeded. Safe to call with
 * a NULL trace; serialized by the trace lock. */
void rule_trace_server_result_add(struct rule_trace *trace, const struct rule_trace_server_result *rr);

#ifdef __cplusplus
}
#endif /*__cplusplus */
#endif /* _DNS_SERVER_RULE_TRACE_H_ */
