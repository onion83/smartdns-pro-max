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

#include "rule_trace.h"
#include "dns_server.h"
#include "rules.h"
#include "smartdns/util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static atomic_t _rule_trace_next_id = ATOMIC_INIT(0);

/* Short names for enum domain_rule types (actions), in enum order. Used by the match
 * summary event so a trace shows which rule types a domain carries. */
static const char *_rule_trace_action_names[DOMAIN_RULE_MAX] = {
	[DOMAIN_RULE_FLAGS] = "flags",
	[DOMAIN_RULE_ADDRESS_IPV4] = "address-ipv4",
	[DOMAIN_RULE_ADDRESS_IPV6] = "address-ipv6",
	[DOMAIN_RULE_NAMESERVER] = "nameserver",
	[DOMAIN_RULE_CHECKSPEED] = "speed-check-mode",
	[DOMAIN_RULE_IPSET] = "ipset",
	[DOMAIN_RULE_NFTSET_IP] = "nftset-ip",
	[DOMAIN_RULE_IPSET_IPV4] = "ipset-ipv4",
	[DOMAIN_RULE_GROUP] = "group",
	[DOMAIN_RULE_NFTSET_IP6] = "nftset-ip6",
	[DOMAIN_RULE_IPSET_IPV6] = "ipset-ipv6",
	[DOMAIN_RULE_HTTPS] = "https",
	[DOMAIN_RULE_SRV] = "srv",
	[DOMAIN_RULE_RESPONSE_MODE] = "response-mode",
	[DOMAIN_RULE_CNAME] = "cname",
	[DOMAIN_RULE_TTL] = "ttl",
	/* DOMAIN_RULE_NAME is deliberately absent: a rule name is attribution
	 * metadata carried in event->rule_name, not an action. */
	[DOMAIN_RULE_TXT] = "txt",
	[DOMAIN_RULE_SOA_TTL] = "soa-ttl",
};

/* The upstream DOMAIN_RULE_FLAGS slot is a 24-bit mask, not an action. The
 * trace does not expose a "flag" concept: in the match summary the mask is
 * expanded into the actions it actually encodes - switch directives under
 * their config names, value-encoded behaviours under the behaviour they
 * produce. Names repeat across bits on purpose; the summary deduplicates. */
static const struct {
	uint32_t bit;
	const char *name;
} _rule_trace_flag_actions[] = {
	{DOMAIN_FLAG_ADDR_SOA, "address"},
	{DOMAIN_FLAG_ADDR_IPV4_SOA, "address"},
	{DOMAIN_FLAG_ADDR_IPV6_SOA, "address"},
	{DOMAIN_FLAG_ADDR_IGN, "ignore"},
	{DOMAIN_FLAG_ADDR_IPV4_IGN, "ignore"},
	{DOMAIN_FLAG_ADDR_IPV6_IGN, "ignore"},
	{DOMAIN_FLAG_IPSET_IGN, "ipset-ignore"},
	{DOMAIN_FLAG_IPSET_IPV4_IGN, "ipset-ignore"},
	{DOMAIN_FLAG_IPSET_IPV6_IGN, "ipset-ignore"},
	{DOMAIN_FLAG_NAMESERVER_IGNORE, "nameserver-ignore"},
	{DOMAIN_FLAG_DUALSTACK_SELECT, "--dualstack-ip-selection"},
	{DOMAIN_FLAG_SMARTDNS_DOMAIN, "smartdns-domain"},
	{DOMAIN_FLAG_NFTSET_INET_IGN, "nftset-ignore"},
	{DOMAIN_FLAG_NFTSET_IP_IGN, "nftset-ignore"},
	{DOMAIN_FLAG_NFTSET_IP6_IGN, "nftset-ignore"},
	{DOMAIN_FLAG_NO_SERVE_EXPIRED, "--no-serve-expired"},
	{DOMAIN_FLAG_CNAME_IGN, "cname-ignore"},
	{DOMAIN_FLAG_NO_CACHE, "--no-cache"},
	{DOMAIN_FLAG_NO_IPALIAS, "--no-ip-alias"},
	{DOMAIN_FLAG_GROUP_IGNORE, "group-ignore"},
	{DOMAIN_FLAG_ENABLE_CACHE, "--enable-cache"},
	{DOMAIN_FLAG_ADDR_HTTPS_SOA, "https-record"},
	{DOMAIN_FLAG_ADDR_HTTPS_IGN, "ignore"},
	{DOMAIN_FLAG_NO_IGNORE_IP, "--no-ignore-ip"},
};

struct rule_trace *rule_trace_new(void)
{
	struct rule_trace *trace = calloc(1, sizeof(*trace));
	if (trace == NULL) {
		return NULL;
	}

	atomic_set(&trace->refcnt, 1);
	trace->id = (unsigned int)atomic_inc_return(&_rule_trace_next_id);
	trace->last_main = -1;
	trace->last_answer = -1;
	pthread_mutex_init(&trace->lock, NULL);
	return trace;
}

struct rule_trace *rule_trace_get(struct rule_trace *trace)
{
	if (trace == NULL) {
		return NULL;
	}

	atomic_add(1, &trace->refcnt);
	return trace;
}

void rule_trace_put(struct rule_trace *trace)
{
	if (trace == NULL) {
		return;
	}

	if (atomic_dec_return(&trace->refcnt) != 0) {
		return;
	}

	pthread_mutex_destroy(&trace->lock);
	free(trace);
}

/* Classify an event centrally so every call site does not have to repeat the
 * DAG semantics. Renderers use role/parent instead of guessing structure from
 * the linear event order. */
static int _rule_trace_event_role(const char *stage, const char *action)
{
	if (strcmp(stage, "match") == 0) {
		return RULE_TRACE_ROLE_MATCH;
	}

	if (strcmp(action, "server") == 0) {
		return RULE_TRACE_ROLE_SERVER;
	}

	if (strcmp(stage, "post") == 0 || strcmp(stage, "response") == 0) {
		return RULE_TRACE_ROLE_POST;
	}

	if (strcmp(stage, "done") == 0) {
		return RULE_TRACE_ROLE_ANSWER;
	}

	if (strcmp(action, "soa") == 0 || strcmp(action, "address") == 0 || strcmp(action, "https-record") == 0 ||
		strcmp(action, "hosts") == 0 || strcmp(action, "cache") == 0 || strcmp(action, "https") == 0 ||
		strcmp(action, "srv") == 0 || strcmp(action, "txt") == 0) {
		return RULE_TRACE_ROLE_TERMINAL;
	}

	if (strcmp(action, "nameserver") == 0 || strcmp(action, "cname") == 0) {
		return RULE_TRACE_ROLE_DECISION;
	}

	return RULE_TRACE_ROLE_MODIFIER;
}

static void _rule_trace_add_event_ex(struct rule_trace *trace, const char *stage, const char *action,
									 const char *rule_name, const char *matched, int state, int terminate,
									 const char *fmt, va_list ap)
{
	struct rule_trace_event_info *event = NULL;
	char detail[sizeof(event->detail)];
	int i = 0;
	int role = 0;

	if (trace == NULL) {
		return;
	}

	vsnprintf(detail, sizeof(detail), fmt, ap);
	role = _rule_trace_event_role(stage, action);

	pthread_mutex_lock(&trace->lock);
	/* Record identical events only once: some instrumented helpers run per
	 * record or per callback and would otherwise flood the trace. */
	for (i = 0; i < trace->event_count; i++) {
		event = &trace->events[i];
		if (strcmp(event->stage, stage) == 0 && strcmp(event->action, action) == 0 &&
			strcmp(event->detail, detail) == 0) {
			pthread_mutex_unlock(&trace->lock);
			return;
		}
	}

	if (trace->event_count >= RULE_TRACE_MAX_EVENTS) {
		pthread_mutex_unlock(&trace->lock);
		return;
	}

	event = &trace->events[trace->event_count];
	event->role = role;
	event->state = state;
	event->terminate = terminate;

	/* Parent/edge semantics, evaluated while still holding the lock so
	 * concurrently appended server replies get a consistent main path:
	 *  - MATCH starts the graph;
	 *  - DECISION/MODIFIER/TERMINAL extend the main path;
	 *  - SERVER hangs off the current main node and does not advance it;
	 *  - ANSWER attaches to the main path and becomes the post anchor;
	 *  - POST attaches to the latest answer (fallback: main path). */
	switch (role) {
	case RULE_TRACE_ROLE_MATCH:
		/* The first summary opens the graph and becomes its root; later
		 * summaries are not graph nodes, they keep the current main path
		 * so subsequent events attach to whatever forked this walk (the
		 * cname rewrite for a child request). */
		event->parent = trace->last_main;
		if (trace->last_main < 0) {
			trace->last_main = trace->event_count;
		}
		break;
	case RULE_TRACE_ROLE_SERVER:
		/* A reply can arrive after the terminal answer was recorded
		 * (query-all-servers keeps collecting results). It is still part
		 * of the concurrent fan-out, so attach it to the node that
		 * started the query, never to the answer it joins into. */
		event->parent = trace->last_main;
		if (event->parent >= 0 && trace->events[event->parent].role == RULE_TRACE_ROLE_ANSWER) {
			event->parent = trace->events[event->parent].parent;
		}
		break;
	case RULE_TRACE_ROLE_ANSWER:
		event->parent = trace->last_main;
		trace->last_answer = trace->event_count;
		trace->last_main = trace->event_count;
		break;
	case RULE_TRACE_ROLE_POST:
		event->parent = trace->last_answer >= 0 ? trace->last_answer : trace->last_main;
		break;
	default:
		event->parent = trace->last_main;
		trace->last_main = trace->event_count;
		break;
	}

	trace->event_count++;
	safe_strncpy(event->stage, stage, sizeof(event->stage));
	safe_strncpy(event->action, action, sizeof(event->action));
	if (rule_name != NULL) {
		safe_strncpy(event->rule_name, rule_name, sizeof(event->rule_name));
	}
	if (matched != NULL) {
		safe_strncpy(event->matched, matched, sizeof(event->matched));
	}
	safe_strncpy(event->detail, detail, sizeof(event->detail));
	pthread_mutex_unlock(&trace->lock);
}

void rule_trace_add_event(struct rule_trace *trace, const char *stage, const char *action, const char *rule_name,
						  const char *matched, int terminate, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	_rule_trace_add_event_ex(trace, stage, action, rule_name, matched, RULE_TRACE_SERVER_UNKNOWN, terminate, fmt, ap);
	va_end(ap);
}

void rule_trace_server_result_add(struct rule_trace *trace, const struct rule_trace_server_result *rr)
{
	struct rule_trace_server_result *slot = NULL;
	int i = 0;

	if (trace == NULL || rr == NULL || rr->server[0] == '\0') {
		return;
	}

	pthread_mutex_lock(&trace->lock);
	for (i = 0; i < trace->server_result_count; i++) {
		slot = &trace->server_results[i];
		if (strcmp(slot->server, rr->server) != 0) {
			continue;
		}
		if (slot->rcode != -1 || rr->rcode == -1) {
			/* keep the first reply; retried replies carry no new information */
			pthread_mutex_unlock(&trace->lock);
			return;
		}
		/* replace a previous error record with the successful reply */
		*slot = *rr;
		pthread_mutex_unlock(&trace->lock);
		return;
	}

	if (trace->server_result_count >= RULE_TRACE_MAX_SERVERS) {
		pthread_mutex_unlock(&trace->lock);
		return;
	}

	slot = &trace->server_results[trace->server_result_count++];
	*slot = *rr;
	pthread_mutex_unlock(&trace->lock);
}

static const char *_rule_trace_request_rule_name(struct dns_request *request)

{
	struct dns_name_rule *name_rule = NULL;

	if (request == NULL || request->domain_rule.rules[DOMAIN_RULE_NAME] == NULL) {
		return "";
	}

	name_rule = (struct dns_name_rule *)request->domain_rule.rules[DOMAIN_RULE_NAME];
	return name_rule->name != NULL ? name_rule->name : "";
}

void rule_trace_add(struct dns_request *request, const char *stage, const char *action, int terminate,
					const char *fmt, ...)
{
	va_list ap;

	if (request == NULL || request->trace == NULL) {
		return;
	}

	va_start(ap, fmt);
	_rule_trace_add_event_ex(request->trace, stage, action, _rule_trace_request_rule_name(request), request->domain,
							 RULE_TRACE_SERVER_UNKNOWN, terminate, fmt, ap);
	va_end(ap);
}

void rule_trace_add_server(struct dns_request *request, int state, const char *fmt, ...)
{
	va_list ap;

	if (request == NULL || request->trace == NULL) {
		return;
	}

	va_start(ap, fmt);
	_rule_trace_add_event_ex(request->trace, "query", "server", _rule_trace_request_rule_name(request),
							 request->domain, state, 0, fmt, ap);
	va_end(ap);
}

void rule_trace_add_set(struct dns_request *request, const char *action, const char *set_name, const char *ip)
{
	struct rule_trace *trace = NULL;
	const char *sep = " += ";
	size_t sep_len = strlen(sep);
	size_t name_len = 0;
	size_t ip_len = 0;
	size_t used = 0;
	int i = 0;

	if (request == NULL || request->trace == NULL || action == NULL || set_name == NULL || ip == NULL) {
		return;
	}

	trace = request->trace;
	name_len = strlen(set_name);
	ip_len = strlen(ip);
	if (ip_len == 0) {
		return;
	}

	pthread_mutex_lock(&trace->lock);
	for (i = 0; i < trace->event_count; i++) {
		struct rule_trace_event_info *ev = &trace->events[i];
		const char *values = NULL;
		const char *p = NULL;

		if (ev->role != RULE_TRACE_ROLE_POST || strcmp(ev->action, action) != 0) {
			continue;
		}
		if (strncmp(ev->detail, set_name, name_len) != 0 ||
			strncmp(ev->detail + name_len, sep, sep_len) != 0) {
			continue;
		}

		values = ev->detail + name_len + sep_len;
		/* Do not emit the same IP twice for one set (multiple A records can
		 * repeat an address). Compare whole comma-separated tokens. */
		for (p = values; *p != '\0';) {
			const char *comma = strstr(p, ", ");
			size_t token_len = comma != NULL ? (size_t)(comma - p) : strlen(p);

			if (token_len == ip_len && strncmp(p, ip, ip_len) == 0) {
				pthread_mutex_unlock(&trace->lock);
				return;
			}
			if (comma == NULL) {
				break;
			}
			p = comma + 2;
		}

		used = strlen(ev->detail);
		if (used >= 4 && strcmp(ev->detail + used - 4, " ...") == 0) {
			break;
		}
		if (used + 2 + ip_len + 1 <= sizeof(ev->detail)) {
			memcpy(ev->detail + used, ", ", 2);
			memcpy(ev->detail + used + 2, ip, ip_len + 1);
		} else if (used + 5 <= sizeof(ev->detail)) {
			memcpy(ev->detail + used, " ...", 5);
		}
		pthread_mutex_unlock(&trace->lock);
		return;
	}
	pthread_mutex_unlock(&trace->lock);

	rule_trace_add(request, "post", action, 0, "%s%s%s", set_name, sep, ip);
}

/* A CNAME pre-rewrite re-walks the same domain, and a child request sharing
 * this trace walks a different domain. Keep one summary per domain: later
 * summaries for an already summarized domain would only repeat the same
 * node in the CLI/DAG. */
static int _rule_trace_has_match_summary(struct rule_trace *trace, const char *domain)
{
	int found = 0;
	int i = 0;

	if (trace == NULL || domain == NULL) {
		return 0;
	}

	pthread_mutex_lock(&trace->lock);
	for (i = 0; i < trace->event_count; i++) {
		if (trace->events[i].role == RULE_TRACE_ROLE_MATCH &&
			strncmp(trace->events[i].matched, domain, sizeof(trace->events[i].matched)) == 0) {
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&trace->lock);
	return found;
}

void rule_trace_match_summary(struct dns_request *request)
{
	char detail[256];
	int pos = 0;
	int found = 0;
	int i = 0;

	if (request == NULL || request->trace == NULL) {
		return;
	}

	if (_rule_trace_has_match_summary(request->trace, request->domain)) {
		return;
	}

	pos = snprintf(detail, sizeof(detail), "actions:");
	for (i = 0; i < DOMAIN_RULE_MAX; i++) {
		const char *name = NULL;

		if (request->domain_rule.rules[i] == NULL) {
			continue;
		}

		if (i == DOMAIN_RULE_NAME) {
			/* The rule name is attribution metadata, not an action: it
			 * produces no behaviour and is already carried by the rule=
			 * field of every event. */
			continue;
		}

		if (i == DOMAIN_RULE_FLAGS) {
			/* Expand the flag mask into the actions it encodes; there
			 * is no "flags" entry in the action list. */
			uint32_t bits = _dns_server_get_rule_flags(request);
			size_t k = 0;
			size_t m = 0;

			for (k = 0; k < sizeof(_rule_trace_flag_actions) / sizeof(_rule_trace_flag_actions[0]); k++) {
				int seen = 0;

				if ((bits & _rule_trace_flag_actions[k].bit) == 0) {
					continue;
				}

				for (m = 0; m < k; m++) {
					/* Names repeat across bits (the three address SOA bits
					 * all name "address"); compare by value so the summary
					 * does not depend on literal pooling. */
					if (strcmp(_rule_trace_flag_actions[m].name, _rule_trace_flag_actions[k].name) == 0 &&
						(bits & _rule_trace_flag_actions[m].bit) != 0) {
						seen = 1;
						break;
					}
				}
				if (seen) {
					continue;
				}

				int n = snprintf(detail + pos, sizeof(detail) - (size_t)pos, "%s%s", found ? "," : " ",
								 _rule_trace_flag_actions[k].name);
				found++;
				if (n < 0 || n >= (int)sizeof(detail) - pos) {
					pos = (int)sizeof(detail) - 1;
					break;
				}
				pos += n;
			}
			if (pos >= (int)sizeof(detail) - 1) {
				break;
			}
			continue;
		}

		name = _rule_trace_action_names[i];
		if (name == NULL) {
			continue;
		}

		int n = snprintf(detail + pos, sizeof(detail) - (size_t)pos, "%s%s", found ? "," : " ", name);
		found++;
		if (n < 0 || n >= (int)sizeof(detail) - pos) {
			pos = (int)sizeof(detail) - 1;
			break;
		}
		pos += n;
	}

	if (found == 0) {
		rule_trace_add(request, "match", "match", 0, "no rule matched");
		return;
	}

	rule_trace_add(request, "match", "match", 0, "%s", detail);
}
