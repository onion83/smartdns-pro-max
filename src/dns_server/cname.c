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

#include "cname.h"
#include "../dns_conf/domain_rule.h"
#include "address.h"
#include "request.h"
#include "rule_trace.h"
#include "rules.h"

#define DNS_LOCAL_CNAME_MAX_HOPS 32

static void _dns_server_finish_ip_rule_cname(struct dns_request *request)
{
	int done = 0;

	pthread_mutex_lock(&request->ip_map_lock);
	if (request->ip_rule_cname_timed_out) {
		pthread_mutex_unlock(&request->ip_map_lock);
		return;
	}
	done = atomic_dec_and_test(&request->ip_rule_cname_wait);
	pthread_mutex_unlock(&request->ip_map_lock);

	if (done) {
		_dns_server_request_complete_with_all_IPs(request, 1);
	}
}

static DNS_CHILD_POST_RESULT _dns_server_process_ip_rule_cname_callback(struct dns_request *request,
																		struct dns_request *child_request,
																		int is_first_resp)
{
	if (is_first_resp) {
		return DNS_CHILD_POST_SKIP;
	}

	if (child_request->rcode == DNS_RC_SERVFAIL && child_request->no_cache) {
		request->no_cache = 1;
	}
	if (child_request->rcode == DNS_RC_NOERROR && child_request->has_ip && !child_request->force_soa) {
		unsigned long bucket;
		struct dns_ip_address *addr_map;
		struct dns_ip_address *replacement = NULL;
		dns_type_t type = child_request->qtype;
		int addr_len = type == DNS_T_A ? DNS_RR_A_LEN : DNS_RR_AAAA_LEN;

		pthread_mutex_lock(&child_request->ip_map_lock);
#ifdef TEST
		if (dns_server_test_ip_rule_cname_event != NULL) {
			dns_server_test_ip_rule_cname_event(request, IP_RULE_CNAME_TEST_REPLACE);
		}
#endif
		pthread_mutex_lock(&request->ip_map_lock);
		if (request->ip_rule_cname_timed_out) {
			/* The client already got its answer without this target. */
			pthread_mutex_unlock(&request->ip_map_lock);
			pthread_mutex_unlock(&child_request->ip_map_lock);
			return DNS_CHILD_POST_SKIP;
		}
		/* The primary address can come from a local answer without an address map. */
		_dns_ip_address_check_add_locked(request, child_request->domain, child_request->ip_addr, type,
										 child_request->ping_time, &replacement);
		if (replacement != NULL) {
			replacement->ip_rule_cname_replacement = 1;
			hash_for_each(child_request->ip_map, bucket, addr_map, node)
			{
				if (addr_map->addr_type != type || memcmp(addr_map->ip_addr, replacement->ip_addr, addr_len) == 0) {
					continue;
				}
				struct dns_ip_address *added = NULL;
				_dns_ip_address_check_add_locked(request, child_request->domain, addr_map->ip_addr, type,
												 addr_map->ping_time, &added);
				if (added != NULL) {
					added->ip_rule_cname_replacement = 1;
				}
			}
			for (int i = 0; i < request->ip_rule_cname_original_count; i++) {
				if (strcasecmp(request->ip_rule_cname_originals[i].target, child_request->domain) != 0) {
					continue;
				}
				request->ip_rule_cname_originals[i].resolved = 1;
				addr_map = _dns_ip_address_get_locked(request, request->ip_rule_cname_originals[i].ip, type);
				if (addr_map != NULL && !addr_map->ip_rule_cname_replacement) {
					hash_del(&addr_map->node);
					atomic_dec(&request->ip_map_num);
					free(addr_map);
				}
			}
			request->has_ip = 1;
			request->has_ping_result = 1;
			request->ip_addr_type = type;
			memcpy(request->ip_addr, replacement->ip_addr, addr_len);
		}
		pthread_mutex_unlock(&request->ip_map_lock);
		pthread_mutex_unlock(&child_request->ip_map_lock);
	}

	_dns_server_finish_ip_rule_cname(request);
	return DNS_CHILD_POST_SKIP;
}

/* Look the targets up as soon as an answer names them, while the other upstreams are still answering. */
void _dns_server_process_ip_rule_cname(struct dns_request *request)
{
	for (;;) {
		int i = 0;
		const char *target = NULL;
		int duplicate = 0;

		pthread_mutex_lock(&request->ip_map_lock);
		if (request->ip_rule_cname_timed_out ||
			request->ip_rule_cname_started_count >= request->ip_rule_cname_original_count) {
			pthread_mutex_unlock(&request->ip_map_lock);
			break;
		}
		i = request->ip_rule_cname_started_count++;
		target = request->ip_rule_cname_originals[i].target;
		for (int j = 0; j < i; j++) {
			if (strcasecmp(request->ip_rule_cname_originals[j].target, target) == 0) {
				duplicate = 1;
				break;
			}
		}
		pthread_mutex_unlock(&request->ip_map_lock);

		if (duplicate) {
			continue;
		}

		struct dns_request *child_request =
			_dns_server_new_child_request(request, target, request->qtype, _dns_server_process_ip_rule_cname_callback);
		if (child_request == NULL) {
			continue;
		}
		child_request->no_ip_rule_cname = 1;
		pthread_mutex_lock(&request->ip_map_lock);
		if (request->ip_rule_cname_timed_out) {
			pthread_mutex_unlock(&request->ip_map_lock);
			request->child_request = NULL;
			child_request->child_callback = NULL;
			child_request->parent_request = NULL;
			_dns_server_request_release(child_request);
			_dns_server_request_release(request);
			break;
		}
		atomic_inc(&request->ip_rule_cname_wait);
		pthread_mutex_unlock(&request->ip_map_lock);
		_dns_server_request_wait_inc(request);
		if (_dns_server_do_query(child_request, 0) == 0) {
			_dns_server_request_release_complete(child_request, 0);
			continue;
		}
		_dns_server_request_wait_dec(request, NULL);
		request->child_request = NULL;
		child_request->child_callback = NULL;
		child_request->parent_request = NULL;
		_dns_server_request_release(child_request);
		_dns_server_finish_ip_rule_cname(request);
		_dns_server_request_release(request);
	}
}

/* All upstreams have answered: complete the request when its targets are ready, otherwise wait for them briefly. */
void _dns_server_ip_rule_cname_query_end(struct dns_request *request)
{
	if (request->ip_rule_cname_original_count == 0) {
		return;
	}

	pthread_mutex_lock(&request->ip_map_lock);
	request->ip_rule_cname_deadline = get_tick_count() + DNS_SERVER_IP_RULE_CNAME_WAIT;
	pthread_mutex_unlock(&request->ip_map_lock);
	_dns_server_finish_ip_rule_cname(request);
}

/* Check deadline and timeout flags under request->ip_map_lock (lock order: request_list_lock -> ip_map_lock). */
int _dns_server_ip_rule_cname_due(struct dns_request *request, unsigned long now)
{
	int due = 0;

	if (request->prefetch != 0) {
		return 0;
	}

	pthread_mutex_lock(&request->ip_map_lock);
	due = request->ip_rule_cname_deadline != 0 && now >= request->ip_rule_cname_deadline &&
		  atomic_read(&request->ip_rule_cname_wait) > 0 && request->ip_rule_cname_timed_out == 0;
	pthread_mutex_unlock(&request->ip_map_lock);
	return due;
}

/* Some targets have not finished in time: answer now with the originals and the targets
 * already resolved. The answer is not cached and lives briefly, so the next query retries. */
void _dns_server_ip_rule_cname_timeout(struct dns_request *request)
{
	pthread_mutex_lock(&request->ip_map_lock);
	if (request->ip_rule_cname_timed_out || atomic_read(&request->ip_rule_cname_wait) <= 0) {
		pthread_mutex_unlock(&request->ip_map_lock);
		return;
	}
	tlog(TLOG_INFO, "ip-rules cname targets of %s not ready, reply with current answers.", request->domain);
	request->ip_rule_cname_timed_out = 1;
	atomic_set(&request->ip_rule_cname_wait, 0);
	if (request->ip_ttl == 0 || request->ip_ttl > DNS_SERVER_IP_RULE_CNAME_TIMEOUT_TTL) {
		request->ip_ttl = DNS_SERVER_IP_RULE_CNAME_TIMEOUT_TTL;
	}
	request->no_cache = 1;
	rule_trace_add(request, "ip-rule", "cname-timeout", 1,
				   "ip-rules cname target lookup timed out, TTL capped");
	pthread_mutex_unlock(&request->ip_map_lock);

	_dns_server_request_complete_with_all_IPs(request, 1);
}

static int _dns_server_has_exact_local_record(struct dns_request *request)
{
	enum domain_rule rule = DOMAIN_RULE_MAX;

	switch (request->qtype) {
	case DNS_T_SRV:
		rule = DOMAIN_RULE_SRV;
		break;
	case DNS_T_HTTPS:
		rule = DOMAIN_RULE_HTTPS;
		break;
	default:
		return 0;
	}

	if (_dns_server_get_dns_rule(request, rule) == NULL) {
		return 0;
	}

	return _dns_server_is_dns_rule_extract_match(request, rule);
}

static DNS_CHILD_POST_RESULT _dns_server_process_cname_callback(struct dns_request *request,
																struct dns_request *child_request, int is_first_resp)
{
	if (_dns_server_request_copy(request, child_request) != 0) {
		return DNS_CHILD_POST_FAIL;
	}
	if (child_request->rcode == DNS_RC_SERVFAIL && child_request->no_cache) {
		request->no_cache = 1;
	}
	if (child_request->rcode == DNS_RC_NOERROR && request->conf->dns_force_no_cname == 0 &&
		child_request->has_soa == 0) {
		safe_strncpy(request->cname, child_request->domain, sizeof(request->cname));
		request->has_cname = 1;
		request->ttl_cname = _dns_server_get_conf_ttl(request, child_request->ip_ttl);
	}

	return DNS_CHILD_POST_SUCCESS;
}

int _dns_server_process_cname_pre(struct dns_request *request)
{
	struct dns_cname_rule *cname = NULL;
	struct dns_request_domain_rule domain_rule;
	uint32_t flags = _dns_server_get_rule_flags(request);

	if (_dns_server_has_bind_flag(request, BIND_FLAG_NO_RULE_CNAME) == 0) {
		return 0;
	}

	if (request->has_cname_loop == 1) {
		return 0;
	}

	if (_dns_server_has_exact_local_record(request)) {
		return 0;
	}

	/* get domain rule flag */
	if (flags & DOMAIN_FLAG_CNAME_IGN) {
		rule_trace_add(request, "action", "cname-ignore", 0, "cname '-': cname rule skipped");
		return 0;
	}

	cname = _dns_server_get_dns_rule(request, DOMAIN_RULE_CNAME);
	if (cname == NULL) {
		return 0;
	}

	request->skip_domain_rule = 0;
	/* Move old rule references to local domain_rule so lookup gets fresh refs. */
	memcpy(&domain_rule, &request->domain_rule, sizeof(domain_rule));
	memset(&request->domain_rule, 0, sizeof(request->domain_rule));
	_dns_server_get_domain_rule_by_domain(request, cname->cname, 0);
	if (request->domain_rule.match_error) {
		_dns_server_domain_rule_release(&domain_rule);
		return -1;
	}
	if (request->domain_rule.rules[DOMAIN_RULE_CNAME] != NULL) {
		_dns_rule_put(request->domain_rule.rules[DOMAIN_RULE_CNAME]);
	}
	request->domain_rule.rules[DOMAIN_RULE_CNAME] = domain_rule.rules[DOMAIN_RULE_CNAME];
	request->domain_rule.is_sub_rule[DOMAIN_RULE_CNAME] = domain_rule.is_sub_rule[DOMAIN_RULE_CNAME];
	domain_rule.rules[DOMAIN_RULE_CNAME] = NULL;
	_dns_server_domain_rule_release(&domain_rule);

	request->no_select_possible_ip = 1;
	safe_strncpy(request->cname, cname->cname, sizeof(request->cname));

	rule_trace_add(request, "query", "cname", 0, "rewrite to %s", cname->cname);

	/* The rule set was replaced by the target domain's rules: record the new
	 * summary so the trace shows the actions that actually apply from here on
	 * instead of the original domain's actions. */
	rule_trace_match_summary(request);

	return 0;
}

static int _dns_server_cname_is_subdomain(const char *domain, const char *parent)
{
	size_t len = strlen(domain);
	size_t suffix = strlen(parent);
	return len > suffix && domain[len - suffix - 1] == '.' && strcasecmp(domain + len - suffix, parent) == 0;
}

int _dns_server_process_cname(struct dns_request *request)
{
	struct dns_cname_rule *cname = NULL;
	const char *child_group_name = NULL;
	int ret = 0;
	struct dns_rule_flags *rule_flag = NULL;

	if (_dns_server_has_bind_flag(request, BIND_FLAG_NO_RULE_CNAME) == 0) {
		return 0;
	}

	if (request->has_cname_loop == 1) {
		return 0;
	}

	/* get domain rule flag */
	rule_flag = _dns_server_get_dns_rule(request, DOMAIN_RULE_FLAGS);
	if (rule_flag != NULL) {
		if ((request->domain_rule.flags_resolved ? request->domain_rule.flags : rule_flag->flags) &
			DOMAIN_FLAG_CNAME_IGN) {
			rule_trace_add(request, "action", "cname-ignore", 0, "cname '-': cname rule skipped");
			return 0;
		}
	}

	cname = _dns_server_get_dns_rule(request, DOMAIN_RULE_CNAME);
	if (cname == NULL) {
		return 0;
	}

	/* A child joining an ancestor's pending query would wait for itself.
	 * Only follow local CNAME edges, not other types of child requests. */
	int depth = 0;
	for (struct dns_request *ancestor = request; ancestor; ancestor = ancestor->parent_request) {
		if (++depth > DNS_LOCAL_CNAME_MAX_HOPS || strcasecmp(cname->cname, ancestor->domain) == 0) {
			if (ancestor == request && !_dns_server_is_dns_rule_extract_match(request, DOMAIN_RULE_CNAME)) {
				/* The target inherited the same suffix rule. Resolve it normally. */
				return 0;
			}
			request->rcode = DNS_RC_SERVFAIL;
			request->no_cache = 1;
			return 1;
		}
		if (ancestor->child_callback != _dns_server_process_cname_callback) {
			break;
		}
	}

	tlog(TLOG_INFO, "query %s with cname %s", request->domain, cname->cname);

	struct dns_request *child_request =
		_dns_server_new_child_request(request, cname->cname, request->qtype, _dns_server_process_cname_callback);
	if (child_request == NULL) {
		tlog(TLOG_ERROR, "malloc failed.\n");
		return -1;
	}

	/* Resolve a target normally if it inherits the same local suffix rule.
	 * A chain that leaves the suffix and returns is not this fallback. */
	struct dns_cname_rule *child_cname = _dns_server_get_dns_rule(child_request, DOMAIN_RULE_CNAME);
	if (child_cname && !_dns_server_is_dns_rule_extract_match(child_request, DOMAIN_RULE_CNAME)) {
		for (struct dns_request *parent = request; parent; parent = parent->parent_request) {
			if (_dns_server_get_dns_rule(parent, DOMAIN_RULE_CNAME) == child_cname &&
				(parent == request || (_dns_server_cname_is_subdomain(request->domain, parent->domain) &&
									   _dns_server_cname_is_subdomain(child_request->domain, parent->domain)))) {
				if (child_request->domain_rule.rules[DOMAIN_RULE_CNAME] != NULL) {
					_dns_rule_put(child_request->domain_rule.rules[DOMAIN_RULE_CNAME]);
					child_request->domain_rule.rules[DOMAIN_RULE_CNAME] = NULL;
				}
				child_request->has_cname_loop = 1;
				break;
			}
			if (parent->child_callback != _dns_server_process_cname_callback) {
				break;
			}
		}
	}

	/* multi-hop cname loop: target domain already appeared in ancestor chain */
	for (struct dns_request *ancestor = request->parent_request; ancestor != NULL; ancestor = ancestor->parent_request) {
		if (strncasecmp(child_request->domain, ancestor->domain, DNS_MAX_CNAME_LEN) == 0) {
			tlog(TLOG_WARN, "cname loop detected, %s -> %s", request->domain, child_request->domain);
			request->rcode = DNS_RC_SERVFAIL;
			request->no_cache = 1;
			child_request->child_callback = NULL;
			child_request->parent_request = NULL;
			request->child_request = NULL;
			_dns_server_request_release_complete(child_request, 0);
			_dns_server_request_release_complete(request, 0);
			_dns_server_request_complete(request);
			return 1;
		}
	}

	child_group_name = _dns_server_get_request_server_groupname(child_request);
	if (child_group_name) {
		/* reset dns group and setup child request domain group again when do query.*/
		child_request->dns_group_name[0] = '\0';
	}

	_dns_server_request_wait_inc(request);
	ret = _dns_server_do_query(child_request, 0);
	if (ret != 0) {
		_dns_server_request_wait_dec(request, NULL);
		tlog(TLOG_ERROR, "do query %s type %d failed.\n", request->domain, request->qtype);
		goto errout;
	}

	_dns_server_request_release_complete(child_request, 0);
	return 1;

errout:
	if (child_request) {
		request->child_request = NULL;
		_dns_server_request_release(child_request);
	}

	return -1;
}
