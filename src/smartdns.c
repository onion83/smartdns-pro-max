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

#include "smartdns/smartdns.h"

#include "dns_conf/geosite.h"
#include "dns_conf/domain_rule.h"
#include "smartdns/lib/art.h"
#include "smartdns/lib/atomic.h"
#include "smartdns/lib/hashtable.h"
#include "smartdns/lib/list.h"
#include "smartdns/lib/rbtree.h"
#include "smartdns/timer.h"
#include "smartdns/tlog.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <syslog.h>
#include <ucontext.h>
#include <unistd.h>

#define MAX_KEY_LEN 64
#define SMARTDNS_PID_FILE "/run/smartdns.pid"
#define SMARTDNS_LEGACY_PID_FILE "/var/run/smartdns.pid"
#define TMP_BUFF_LEN_32 32
#define SMARTDNS_RESTART_CODE 253
#define SMARTDNS_CRASH_CODE 254

typedef enum {
	SMARTDNS_RUN_MONITOR_OK = 0,
	SMARTDNS_RUN_MONITOR_ERROR = 1,
	SMARTDNS_RUN_MONITOR_EXIT = 2,
} smartdns_run_monitor_ret;

static int verbose_screen;
static int exit_status;
static int exit_restart;
static volatile sig_atomic_t exit_stop;
static volatile sig_atomic_t exit_signal;
static char *check_domain_rule_name = NULL;
static int check_domain_rule_clear_cache = 0;
static int check_domain_rule_query_all_servers = 0;
static char *check_domain_record_type = NULL;

static int _smartdns_trace_domain_rule(const char *domain, int qtype, int clear_cache, int query_all_servers);

/* Map a record type name (A, AAAA, MX, ...) to its DNS type id. Returns 0 for
 * unknown names. */
static int _smartdns_parse_record_type(const char *name)
{
	if (name == NULL || name[0] == '\0') {
		return DNS_T_A;
	}
	if (strcasecmp(name, "A") == 0) {
		return DNS_T_A;
	} else if (strcasecmp(name, "AAAA") == 0) {
		return DNS_T_AAAA;
	} else if (strcasecmp(name, "CNAME") == 0) {
		return DNS_T_CNAME;
	} else if (strcasecmp(name, "NS") == 0) {
		return DNS_T_NS;
	} else if (strcasecmp(name, "MX") == 0) {
		return DNS_T_MX;
	} else if (strcasecmp(name, "SRV") == 0) {
		return DNS_T_SRV;
	} else if (strcasecmp(name, "TXT") == 0) {
		return DNS_T_TXT;
	} else if (strcasecmp(name, "SOA") == 0) {
		return DNS_T_SOA;
	} else if (strcasecmp(name, "PTR") == 0) {
		return DNS_T_PTR;
	} else if (strcasecmp(name, "HTTPS") == 0) {
		return DNS_T_HTTPS;
	}
	return 0;
}

static void _help(void)
{
	/* clang-format off */
	char *help = ""
		"Usage: smartdns [OPTION]...\n"
		"Start smartdns server.\n"
		"  -f            run foreground.\n"
		"  -c [conf]     config file.\n"
		"  -t            test configuration and exit.\n"
		"  -p [pid]      pid file path, '-' means don't create pid file.\n"
		"  -R            restart smartdns when crash.\n"
		"  -S            ignore segment fault signal.\n"
		"  -x            verbose screen.\n"
		"  -v            display version.\n"
		"  -h            show this help message.\n"
		""
		"Debug options:\n"
#ifdef DEBUG
		"  -N [file]     dump dns packet to file.\n"
#endif
		"  --cache-print [file]  print cache.\n"
		"  --is-quic-supported   is quic http3 supported.\n"
		"  --check-domain-rule [domain]  check which rule group a domain matches, with the full action-chain trace.\n"
		"  --clear-cache         clear cached entries of the checked domain first, then re-query.\n"
		"  --query-all-servers   query all servers in the group (including fallback), results are not cached.\n"
		"  --check-record-type   record type for --check-domain-rule: A AAAA CNAME NS MX SRV TXT SOA PTR HTTPS (default A).\n"
		""

		"Online help: https://smartdns.github.io/smartdns\n"
		"Copyright (C) Nick Peng <pymumu@gmail.com>\n"
		;
	/* clang-format on */
	printf("%s", help);
}

static void _smartdns_get_version(char *str_ver, int str_ver_len)
{
	char commit_ver[TMP_BUFF_LEN_32 * 2] = {0};
#ifdef COMMIT_VERSION
	snprintf(commit_ver, sizeof(commit_ver), " (%s_%s)", COMMIT_VERSION, geosite_build_version());
#endif

#ifdef SMARTDNS_VERSION
	const char *ver = SMARTDNS_VERSION;
	snprintf(str_ver, str_ver_len, "%s%s", ver, commit_ver);
#else
	struct tm tm;
	get_compiled_time(&tm);
	snprintf(str_ver, str_ver_len, "1.%.4d%.2d%.2d-%.2d%.2d%s", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			 tm.tm_hour, tm.tm_min, commit_ver);
#endif
}

const char *smartdns_version(void)
{
	static char str_ver[256] = {0};
	if (str_ver[0] == 0) {
		_smartdns_get_version(str_ver, sizeof(str_ver));
	}
	return str_ver;
}

static void _show_version(void)
{
	char str_ver[256] = {0};
	_smartdns_get_version(str_ver, sizeof(str_ver));
	printf("smartdns %s\n", str_ver);
}

static int _smartdns_load_from_resolv_file(const char *resolv_file)
{
	FILE *fp = NULL;
	char line[MAX_LINE_LEN];
	char key[MAX_KEY_LEN] = {0};
	char value[MAX_LINE_LEN];
	char ns_ip[DNS_MAX_IPLEN];
	int port = PORT_NOT_DEFINED;
	int ret = -1;

	int filed_num = 0;

	fp = fopen(resolv_file, "r");
	if (fp == NULL) {
		tlog(TLOG_ERROR, "open %s failed, %s", resolv_file, strerror(errno));
		return -1;
	}

	while (fgets(line, MAX_LINE_LEN, fp)) {
		filed_num = sscanf(line, "%63s %1023[^\r\n]s", key, value);

		if (filed_num != 2) {
			continue;
		}

		if (strncmp(key, "nameserver", MAX_KEY_LEN - 1) != 0) {
			continue;
		}

		if (parse_ip(value, ns_ip, &port) != 0) {
			continue;
		}

		if (port == PORT_NOT_DEFINED) {
			port = DEFAULT_DNS_PORT;
		}

		safe_strncpy(dns_conf.servers[dns_conf.server_num].server, ns_ip, DNS_MAX_IPLEN);
		dns_conf.servers[dns_conf.server_num].port = port;
		dns_conf.servers[dns_conf.server_num].type = DNS_SERVER_UDP;
		dns_conf.servers[dns_conf.server_num].set_mark = -1;
		dns_conf.server_num++;
		ret = 0;
	}

	fclose(fp);

	return ret;
}

static int _smartdns_load_from_resolv(void)
{
	return _smartdns_load_from_resolv_file(dns_conf.dns_resolv_file);
}

static int _smartdns_load_from_default_resolv(void)
{
	return _smartdns_load_from_resolv_file(DNS_RESOLV_FILE);
}

static int _smartdns_prepare_server_flags(struct client_dns_server_flags *flags, struct dns_servers *server)
{
	memset(flags, 0, sizeof(*flags));
	switch (server->type) {
	case DNS_SERVER_HTTP3:
	case DNS_SERVER_HTTPS: {
		struct client_dns_server_flag_https *flag_http = &flags->https;
		if (server->spki[0] != 0) {
			flag_http->spi_len =
				dns_client_spki_decode(server->spki, (unsigned char *)flag_http->spki, sizeof(flag_http->spki));
			if (flag_http->spi_len <= 0) {
				tlog(TLOG_ERROR, "decode spki failed, %s:%d", server->server, server->port);
				return -1;
			}
		}
		safe_strncpy(flag_http->hostname, server->hostname, sizeof(flag_http->hostname));
		safe_strncpy(flag_http->path, server->path, sizeof(flag_http->path));
		safe_strncpy(flag_http->httphost, server->httphost, sizeof(flag_http->httphost));
		safe_strncpy(flag_http->tls_host_verify, server->tls_host_verify, sizeof(flag_http->tls_host_verify));
		safe_strncpy(flag_http->alpn, server->alpn, DNS_MAX_ALPN_LEN);
		flag_http->skip_check_cert = server->skip_check_cert;
	} break;
	case DNS_SERVER_QUIC:
	case DNS_SERVER_TLS: {
		struct client_dns_server_flag_tls *flag_tls = &flags->tls;
		if (server->spki[0] != 0) {
			flag_tls->spi_len =
				dns_client_spki_decode(server->spki, (unsigned char *)flag_tls->spki, sizeof(flag_tls->spki));
			if (flag_tls->spi_len <= 0) {
				tlog(TLOG_ERROR, "decode spki failed, %s:%d", server->server, server->port);
				return -1;
			}
		}
		safe_strncpy(flag_tls->hostname, server->hostname, sizeof(flag_tls->hostname));
		safe_strncpy(flag_tls->tls_host_verify, server->tls_host_verify, sizeof(flag_tls->tls_host_verify));
		safe_strncpy(flag_tls->alpn, server->alpn, DNS_MAX_ALPN_LEN);
		flag_tls->skip_check_cert = server->skip_check_cert;
	} break;
	case DNS_SERVER_UDP:
	case DNS_SERVER_TCP:
		break;
	default:
		return -1;
		break;
	}

	flags->type = server->type;
	flags->server_flag = server->server_flag;
	flags->result_flag = server->result_flag;
	flags->set_mark = server->set_mark;
	flags->drop_packet_latency_ms = server->drop_packet_latency_ms;
	flags->tcp_keepalive = server->tcp_keepalive;
	flags->subnet_all_query_types = server->subnet_all_query_types;
	flags->fallback = server->fallback;
	safe_strncpy(flags->proxyname, server->proxyname, sizeof(flags->proxyname));
	safe_strncpy(flags->ifname, server->ifname, sizeof(flags->ifname));
	if (server->ipv4_ecs.enable) {
		flags->ipv4_ecs.enable = 1;
		safe_strncpy(flags->ipv4_ecs.ip, server->ipv4_ecs.ip, sizeof(flags->ipv4_ecs.ip));
		flags->ipv4_ecs.subnet = server->ipv4_ecs.subnet;
	}

	if (server->ipv6_ecs.enable) {
		flags->ipv6_ecs.enable = 1;
		safe_strncpy(flags->ipv6_ecs.ip, server->ipv6_ecs.ip, sizeof(flags->ipv6_ecs.ip));
		flags->ipv6_ecs.subnet = server->ipv6_ecs.subnet;
	}

	return 0;
}

static int _smartdns_add_servers(void)
{
	unsigned long i = 0;
	int j = 0;
	int ret = 0;
	struct dns_server_groups *group = NULL;
	struct dns_servers *server = NULL;
	struct client_dns_server_flags flags;

	for (i = 0; i < (unsigned int)dns_conf.server_num; i++) {
		if (_smartdns_prepare_server_flags(&flags, &dns_conf.servers[i]) != 0) {
			tlog(TLOG_ERROR, "prepare server flags failed, %s:%d", dns_conf.servers[i].server,
				 dns_conf.servers[i].port);
			return -1;
		}

		ret = dns_client_add_server(dns_conf.servers[i].server, dns_conf.servers[i].port, dns_conf.servers[i].type,
									&flags);
		if (ret != 0) {
			tlog(TLOG_ERROR, "add server failed, %s:%d", dns_conf.servers[i].server, dns_conf.servers[i].port);
			return -1;
		}
	}

	hash_for_each(dns_group_table.group, i, group, node)
	{
		ret = dns_client_add_group(group->group_name);
		if (ret != 0) {
			tlog(TLOG_ERROR, "add group failed, %s", group->group_name);
			return -1;
		}

		for (j = 0; j < group->server_num; j++) {
			server = group->servers[j];
			if (server == NULL) {
				continue;
			}

			if (_smartdns_prepare_server_flags(&flags, server) != 0) {
				tlog(TLOG_ERROR, "prepare server flags failed, %s:%d", server->server, server->port);
				return -1;
			}

			ret = dns_client_add_to_group(group->group_name, server->server, server->port, server->type, &flags);
			if (ret != 0) {
				tlog(TLOG_ERROR, "add server %s to group %s failed", server->server, group->group_name);
				return -1;
			}
		}
	}

	return 0;
}

static int _proxy_add_servers(void)
{
	unsigned long i = 0;
	struct hlist_node *tmp = NULL;
	struct dns_proxy_names *proxy = NULL;
	struct dns_proxy_servers *server = NULL;
	struct dns_proxy_servers *server_tmp = NULL;

	hash_for_each_safe(dns_proxy_table.proxy, i, tmp, proxy, node)
	{
		list_for_each_entry_safe(server, server_tmp, &proxy->server_list, list)
		{
			struct proxy_info info;
			memset(&info, 0, sizeof(info));
			info.type = server->type;
			info.port = server->port;
			safe_strncpy(info.server, server->server, PROXY_MAX_IPLEN);
			safe_strncpy(info.username, server->username, PROXY_MAX_NAMELEN);
			safe_strncpy(info.password, server->password, PROXY_MAX_NAMELEN);
			info.use_domain = server->use_domain;
			proxy_add(proxy->proxy_name, &info);
		}
	}

	return 0;
}

static int _smartdns_plugin_init(void)
{
	int ret = 0;
	unsigned long i = 0;
	struct dns_conf_plugin *plugin = NULL;
	struct hlist_node *tmp = NULL;

	ret = dns_server_plugin_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "init plugin failed.");
		goto errout;
	}

	hash_for_each_safe(dns_conf_plugin_table.plugins, i, tmp, plugin, node)
	{
		ret = dns_plugin_add(plugin->file, plugin->argc, plugin->args, plugin->args_len);
		if (ret != 0) {
			goto errout;
		}
	}

	return 0;
errout:
	return -1;
}

static int _smartdns_plugin_exit(void)
{
	dns_server_plugin_exit();
	return 0;
}

static int _smartdns_create_cert(void)
{
	uid_t uid = 0;
	gid_t gid = 0;
	char san[PATH_MAX] = {0};
	/* 13 month */
	int validity_days = 13 * 30;
	char append_san[DNS_MAX_PATH] = {0};
	int has_cert_path = dns_conf.bind_ca_file[0] != 0;
	int has_key_path = dns_conf.bind_ca_key_file[0] != 0;
	int auto_generate = dns_conf.bind_cert_generate;

	if (dns_conf.need_cert == 0) {
		return 0;
	}

	if (auto_generate < 0) {
		auto_generate = !has_cert_path && !has_key_path;
	}

	if (auto_generate == 0 && has_cert_path && has_key_path) {
		return 0;
	}

	if (dns_conf.bind_ca_file[0] == 0) {
		conf_get_conf_fullpath("smartdns-cert.pem", dns_conf.bind_ca_file, sizeof(dns_conf.bind_ca_file));
	}
	if (dns_conf.bind_ca_key_file[0] == 0) {
		conf_get_conf_fullpath("smartdns-key.pem", dns_conf.bind_ca_key_file, sizeof(dns_conf.bind_ca_key_file));
	}
	if (dns_conf.bind_root_ca_key_file[0] == 0) {
		conf_get_conf_fullpath("smartdns-root-key.pem", dns_conf.bind_root_ca_key_file,
							   sizeof(dns_conf.bind_root_ca_key_file));
	}

	if (auto_generate == 0) {
		return 0;
	}

	if (access(dns_conf.bind_ca_file, F_OK) == 0 && access(dns_conf.bind_ca_key_file, F_OK) == 0) {
		if (is_cert_valid(dns_conf.bind_ca_file)) {
			return 0;
		}

		if (access(dns_conf.bind_root_ca_key_file, R_OK) != 0) {
			tlog(TLOG_WARN, "root ca key file %s is not found, can not regenerate cert file.",
				 dns_conf.bind_root_ca_key_file);
			return 0;
		}
		unlink(dns_conf.bind_ca_file);
		unlink(dns_conf.bind_ca_key_file);
		tlog(TLOG_WARN, "regenerate cert with root ca key %s", dns_conf.bind_root_ca_key_file);
	}

	if (dns_conf_get_ddns_domain()[0] != 0) {
		snprintf(append_san, sizeof(append_san), "DNS:%s", dns_conf_get_ddns_domain());
	}

	if (dns_conf.bind_cert_san[0] != 0) {
		size_t san_len = strlen(append_san);
		int len = snprintf(append_san + san_len, sizeof(append_san) - san_len, "%s%s", san_len > 0 ? "," : "",
						   dns_conf.bind_cert_san);
		if (len < 0 || (size_t)len >= sizeof(append_san) - san_len) {
			tlog(TLOG_WARN, "generate cert san failed.");
			return -1;
		}
	}

	if (generate_cert_san(san, sizeof(san), append_san) != 0) {
		tlog(TLOG_WARN, "generate cert san failed.");
		return -1;
	}

	if (dns_conf.bind_ca_validity_days > 0) {
		validity_days = dns_conf.bind_ca_validity_days;
	}

	if (generate_cert_key(dns_conf.bind_ca_key_file, dns_conf.bind_ca_file, dns_conf.bind_root_ca_key_file, san,
						  validity_days) != 0) {
		tlog(TLOG_WARN, "Generate default ssl cert and key file failed. %s", strerror(errno));
		return -1;
	}

	int unused __attribute__((unused)) = 0;

	if (get_uid_gid(&uid, &gid) != 0) {
		return 0;
	}

	unused = chown(dns_conf.bind_ca_file, uid, gid);
	unused = chown(dns_conf.bind_ca_key_file, uid, gid);

	return 0;
}

int smartdns_get_cert(char *key, char *cert)
{
	if (dns_conf.need_cert == 0) {
		dns_conf.need_cert = 1;
	}

	if (_smartdns_create_cert() != 0) {
		tlog(TLOG_WARN, "generate ssl cert and key file failed. %s", strerror(errno));
		return -1;
	}

	if (key != NULL) {
		safe_strncpy(key, dns_conf.bind_ca_key_file, PATH_MAX);
	}

	if (cert != NULL) {
		safe_strncpy(cert, dns_conf.bind_ca_file, PATH_MAX);
	}

	return 0;
}

static int _smartdns_init_ssl(void)
{
#if OPENSSL_API_COMPAT < 0x10100000L
	SSL_load_error_strings();
	SSL_library_init();
	OpenSSL_add_all_algorithms();
	SSL_CRYPTO_thread_setup();
#endif
	return 0;
}

static int _smartdns_destroy_ssl(void)
{
#if OPENSSL_API_COMPAT < 0x10100000L
	SSL_CRYPTO_thread_cleanup();
	ERR_free_strings();
	EVP_cleanup();
#endif
	return 0;
}

static const char *_smartdns_log_path(void)
{
	char *logfile = SMARTDNS_LOG_FILE;

	if (dns_conf.log_file[0] != 0) {
		logfile = dns_conf.log_file;
	}

	return logfile;
}

static int _smartdns_tlog_output_syslog_callback(struct tlog_loginfo *info, const char *buff, int bufflen,
												 void *private_data)
{
	int syslog_level = LOG_INFO;
	switch (info->level) {
	case TLOG_ERROR:
		syslog_level = LOG_ERR;
		break;
	case TLOG_WARN:
		syslog_level = LOG_WARNING;
		break;
	case TLOG_NOTICE:
		syslog_level = LOG_NOTICE;
		break;
	case TLOG_INFO:
		syslog_level = LOG_INFO;
		break;
	case TLOG_DEBUG:
		syslog_level = LOG_DEBUG;
		break;
	default:
		syslog_level = LOG_INFO;
		break;
	}

	syslog(syslog_level, "%.*s", bufflen, buff);
	return bufflen;
}

static int _smartdns_tlog_output_callback(struct tlog_loginfo *info, const char *buff, int bufflen, void *private_data)
{
	smartdns_plugin_func_server_log_callback((smartdns_log_level)info->level, buff, bufflen);

	if (dns_conf.log_syslog) {
		return _smartdns_tlog_output_syslog_callback(info, buff, bufflen, private_data);
	}

	return tlog_write_log(buff, bufflen);
}

static int _smartdns_init_log(void)
{
	const char *logfile = _smartdns_log_path();
	char logdir[PATH_MAX] = {0};
	int logbuffersize = 0;
	int enable_log_screen = 0;
	int ret = 0;

	if (get_system_mem_size() > 1024 * 1024 * 1024) {
		logbuffersize = 1024 * 1024;
	}

	safe_strncpy(logdir, _smartdns_log_path(), PATH_MAX);
	if (verbose_screen != 0 || dns_conf.log_console != 0 || access(dir_name(logdir), W_OK) != 0) {
		enable_log_screen = 1;
	}

	unsigned int tlog_flag = TLOG_NONBLOCK;
	if (enable_log_screen == 1) {
		tlog_flag |= TLOG_SCREEN;
	}

	if (dns_conf.log_color_mode) {
		tlog_flag |= TLOG_SEGMENT;
		if (enable_log_screen) {
			tlog_flag |= TLOG_SCREEN_COLOR;
		}
	}

	if (dns_conf.log_syslog) {
		tlog_flag |= TLOG_SEGMENT;
		tlog_flag |= TLOG_FORMAT_NO_PREFIX;
	}

	ret = tlog_init(logfile, dns_conf.log_size, dns_conf.log_num, logbuffersize, tlog_flag);
	if (ret != 0) {
		tlog(TLOG_ERROR, "start tlog failed.\n");
		goto errout;
	}

	if (enable_log_screen) {
		tlog_setlogscreen(1);
		verbose_screen = 1;
	}

	tlog_reg_log_output_func(_smartdns_tlog_output_callback, NULL);

	tlog_setlevel(dns_conf.log_level);
	if (dns_conf.log_file_mode > 0) {
		tlog_set_permission(tlog_get_root(), dns_conf.log_file_mode, dns_conf.log_file_mode);
	}

	return 0;

errout:
	return -1;
}

static int _smartdns_init_load_from_resolv(void)
{
	int ret = 0;
	int i = 0;

	for (i = 0; i < 180 && dns_conf.server_num <= 0; i++) {
		ret = _smartdns_load_from_resolv();
		if (ret == 0) {
			continue;
		}

		/* try load from default resolv.conf file */
		if (i > 30 && strncmp(dns_conf.dns_resolv_file, DNS_RESOLV_FILE, MAX_LINE_LEN) != 0) {
			ret = _smartdns_load_from_default_resolv();
			if (ret == 0) {
				continue;
			}
		}

		tlog(TLOG_DEBUG, "load dns from resolv failed, retry after 1s, retry times %d.", i + 1);
		sleep(1);
	}

	if (dns_conf.server_num <= 0) {
		goto errout;
	}

	return 0;
errout:
	return -1;
}

static int _smartdns_init(void)
{
	int ret = 0;
	char str_ver[256] = {0};

	if (_smartdns_init_log() != 0) {
		tlog(TLOG_ERROR, "init log failed.");
		goto errout;
	}

	_smartdns_get_version(str_ver, sizeof(str_ver));

	tlog(TLOG_NOTICE, "smartdns starting...(Copyright (C) Nick Peng <pymumu@gmail.com>, build: %s)", str_ver);

	if (dns_timer_init() != 0) {
		tlog(TLOG_ERROR, "init timer failed.");
		goto errout;
	}

	if (_smartdns_init_ssl() != 0) {
		tlog(TLOG_ERROR, "init ssl failed.");
		goto errout;
	}

	if (_smartdns_init_load_from_resolv() != 0) {
		tlog(TLOG_ERROR, "no dns server found, exit...");
		goto errout;
	}

	ret = fast_ping_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "start ping failed.\n");
		goto errout;
	}

	ret = proxy_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "start proxy failed.\n");
		goto errout;
	}

	ret = _proxy_add_servers();
	if (ret != 0) {
		tlog(TLOG_ERROR, "add proxy servers failed.");
	}

	ret = dns_stats_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "start dns stats failed.\n");
		goto errout;
	}

	ret = dns_server_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "start dns server failed.\n");
		goto errout;
	}

	ret = dns_client_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "start dns client failed.\n");
		goto errout;
	}

	ret = _smartdns_add_servers();
	if (ret != 0) {
		tlog(TLOG_ERROR, "add servers failed.");
		goto errout;
	}

	ret = _smartdns_plugin_init();
	if (ret != 0) {
		tlog(TLOG_ERROR, "init plugin failed.");
		goto errout;
	}

	return 0;
errout:

	return -1;
}

static int _smartdns_run(void)
{
	return dns_server_run();
}

static void _smartdns_exit(void)
{
	geosite_db_shutdown();
	_smartdns_plugin_exit();
	/* Stop cache timers first so no expiry callback runs while client/server are being freed. */
	dns_timer_stop();
	/* Client and ping cleanup may complete server requests. Keep server/cache alive until both are drained. */
	dns_client_exit();
	fast_ping_exit();
	dns_server_exit();
	proxy_exit();
	dns_stats_exit();
	_smartdns_destroy_ssl();
	dns_timer_destroy();
	tlog_exit();
	dns_server_load_exit();
}

static void _sig_exit(int signo)
{
	/* No log here: the signal may have interrupted one. */
	exit_stop = 1;
	exit_signal = signo;
	dns_server_stop();
}

static void _sig_error_exit(int signo, siginfo_t *siginfo, void *ct)
{
	unsigned long PC = 0;
	ucontext_t *context = ct;
	const char *arch = NULL;
	const char *build_info = "";
#ifdef SMARTDNS_VERSION
	build_info = SMARTDNS_VERSION;
#else
	build_info = __DATE__ " " __TIME__;
#endif
#if defined(__i386__)
	int *pgregs = (int *)(&(context->uc_mcontext.gregs));
	PC = pgregs[REG_EIP];
	arch = "i386";
#elif defined(__x86_64__)
	int *pgregs = (int *)(&(context->uc_mcontext.gregs));
	PC = pgregs[REG_RIP];
	arch = "x86_64";
#elif defined(__arm__)
	PC = context->uc_mcontext.arm_pc;
	arch = "arm";
#elif defined(__aarch64__)
	PC = context->uc_mcontext.pc;
	arch = "arm64";
#elif defined(__mips__)
	PC = context->uc_mcontext.pc;
	arch = "mips";
#endif
	tlog(TLOG_FATAL,
		 "process exit with signal %d, code = %d, errno = %d, pid = %d, self = %d, pc = %#lx, addr = %#lx, build("
		 "%s %s)\n",
		 signo, siginfo->si_code, siginfo->si_errno, siginfo->si_pid, getpid(), PC, (unsigned long)siginfo->si_addr,
		 build_info, arch);
	print_stack();
	sleep(1);
	_exit(SMARTDNS_CRASH_CODE);
}

static int sig_list[] = {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE};

static int sig_num = sizeof(sig_list) / sizeof(int);

static void _reg_signal(void)
{
	struct sigaction act;
	struct sigaction old;
	int i = 0;
	act.sa_sigaction = _sig_error_exit;
	sigemptyset(&act.sa_mask);
	act.sa_flags = SA_RESTART | SA_SIGINFO;

	for (i = 0; i < sig_num; i++) {
		sigaction(sig_list[i], &act, &old);
	}
}

static int _smartdns_create_logdir(void)
{
	int ret = create_dir_with_perm(_smartdns_log_path());
	if (ret == -2) {
		tlog_set_maxlog_count(0);
	} else if (ret != 0) {
		return -1;
	}

	return 0;
}

static int _smartdns_create_cache_dir(void)
{
	int ret = create_dir_with_perm(dns_conf_get_cache_dir());
	if (ret == -2) {
		if (dns_conf.cache_file[0] == '\0') {
			safe_strncpy(dns_conf.cache_file, SMARTDNS_TMP_CACHE_FILE, sizeof(dns_conf.cache_file));
		}
	} else if (ret != 0) {
		return -1;
	}

	return 0;
}

static int _smartdns_create_datadir(void)
{
	uid_t uid = 0;
	gid_t gid = 0;
	struct stat sb;
	char data_dir[PATH_MAX] = {0};
	int unused __attribute__((unused)) = 0;

	safe_strncpy(data_dir, dns_conf_get_data_dir(), PATH_MAX);

	if (get_uid_gid(&uid, &gid) != 0) {
		return -1;
	}

	mkdir(data_dir, 0750);
	if (stat(data_dir, &sb) != 0) {
		tlog(TLOG_DEBUG, "create dir %s failed, %s", data_dir, strerror(errno));
		return -1;
	}

	if (sb.st_uid == uid && sb.st_gid == gid && (sb.st_mode & 0700) == 0700) {
		return 0;
	}

	if (chown(data_dir, uid, gid) != 0) {
		if (dns_conf.cache_file[0] == '\0') {
			safe_strncpy(dns_conf.cache_file, SMARTDNS_DATA_DIR, sizeof(dns_conf.cache_file));
		}
	}

	unused = chmod(data_dir, 0750);
	unused = chown(dns_conf_get_data_dir(), uid, gid);
	return 0;
}

static int _set_rlimit(void)
{
	struct rlimit value;
	value.rlim_cur = 40;
	value.rlim_max = 40;
	setrlimit(RLIMIT_NICE, &value);

	value.rlim_cur = 1024 * 10;
	value.rlim_max = 1024 * 10;
	setrlimit(RLIMIT_NOFILE, &value);
	return 0;
}

static int _smartdns_init_pre(void)
{
	int ret = -1;
	_smartdns_create_logdir();
	_smartdns_create_cache_dir();
	ret = _smartdns_create_datadir();
	if (ret != 0) {
		tlog(TLOG_DEBUG, "create data dir failed.");
	}

	_set_rlimit();

	if (_smartdns_create_cert() != 0) {
		tlog(TLOG_ERROR, "create cert failed.");
		return -1;
	}

	return 0;
}

static volatile sig_atomic_t _smartdns_child_pid = 0;
static volatile sig_atomic_t _smartdns_child_restart = 0;

static void _smartdns_run_monitor_sig(int sig)
{
	if (sig == SIGHUP) {
		if (_smartdns_child_pid > 0) {
			_smartdns_child_restart = 1;
			kill(_smartdns_child_pid, SIGTERM);
		}
		return;
	}

	if (_smartdns_child_pid > 0) {
		kill(_smartdns_child_pid, SIGTERM);
		while (waitpid(_smartdns_child_pid, NULL, 0) < 0 && errno == EINTR) {
		}
	}

	_exit(0);
}

static int _smartdns_monitor_child_status = 0;

static smartdns_run_monitor_ret _smartdns_run_monitor(int restart_when_crash, int is_run_as_daemon)
{
	pid_t pid;
	int status;

	if (restart_when_crash == 0) {
		return SMARTDNS_RUN_MONITOR_OK;
	}

	if (is_run_as_daemon) {
		int child_status = -1;
		switch (daemon_run(&child_status)) {
		case DAEMON_RET_CHILD_OK:
			break;
		case DAEMON_RET_PARENT_OK:
			_smartdns_monitor_child_status = child_status;
			return SMARTDNS_RUN_MONITOR_EXIT;
		default:
			return SMARTDNS_RUN_MONITOR_ERROR;
		}
	}

	daemon_kickoff(0, 1);

	sigset_t monitor_signals, old_mask;
	sigemptyset(&monitor_signals);
	sigaddset(&monitor_signals, SIGTERM);
	sigaddset(&monitor_signals, SIGHUP);

restart:
	/* Publish the new PID before handling a pending stop or reload. */
	sigprocmask(SIG_BLOCK, &monitor_signals, &old_mask);
	pid = fork();
	if (pid < 0) {
		sigprocmask(SIG_SETMASK, &old_mask, NULL);
		fprintf(stderr, "fork failed, %s\n", strerror(errno));
		return SMARTDNS_RUN_MONITOR_ERROR;
	} else if (pid == 0) {
		signal(SIGTERM, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		sigprocmask(SIG_SETMASK, &old_mask, NULL);
		return SMARTDNS_RUN_MONITOR_OK;
	}

	_smartdns_child_pid = pid;

	signal(SIGTERM, _smartdns_run_monitor_sig);
	signal(SIGHUP, _smartdns_run_monitor_sig);
	sigprocmask(SIG_SETMASK, &old_mask, NULL);
	while (true) {
		pid = waitpid(-1, &status, 0);
		if (pid == _smartdns_child_pid) {
			int need_restart = 0;
			char signalmsg[64] = {0};

			_smartdns_child_pid = 0;
			if (_smartdns_child_restart || (WIFEXITED(status) && WEXITSTATUS(status) == SMARTDNS_RESTART_CODE)) {
				_smartdns_child_restart = 0;
				goto restart;
			}

			if (WIFEXITED(status) && WEXITSTATUS(status) == SMARTDNS_CRASH_CODE) {
				need_restart = 1;
			} else if (WIFEXITED(status) && WEXITSTATUS(status) == 255) {
				fprintf(stderr, "run daemon failed, please check log.\n");
			} else if (WIFSIGNALED(status)) {
				switch (WTERMSIG(status)) {
				case SIGSEGV:
				case SIGABRT:
				case SIGBUS:
				case SIGILL:
				case SIGFPE:
					snprintf(signalmsg, sizeof(signalmsg), " with signal %d", WTERMSIG(status));
					need_restart = 1;
					break;
				default:
					break;
				}
			}

			if (need_restart == 1) {
				printf("smartdns crashed%s, restart...\n", signalmsg);
				goto restart;
			}
			break;
		}

		if (pid < 0) {
			sleep(1);
		}
	}

	return SMARTDNS_RUN_MONITOR_ERROR;
}

static void _smartdns_print_error_tip(void)
{
	char buff[4096];
	char *log_path = realpath(_smartdns_log_path(), buff);

	if (log_path != NULL && access(log_path, F_OK) == 0) {
		fprintf(stderr, "run daemon failed, please check log at %s\n", log_path);
	}
}

void smartdns_exit(int status)
{
	exit_stop = 1;
	exit_status = status;
	dns_server_stop();
}

void smartdns_restart(void)
{
	exit_restart = 1;
	dns_server_stop();
}

static const char *smartdns_exec_dir(void)
{
	static char start_dir[PATH_MAX] = {0};
	if (start_dir[0] == 0) {
		if (getcwd(start_dir, sizeof(start_dir)) == NULL) {
			snprintf(start_dir, sizeof(start_dir), ".");
		}
	}
	return start_dir;
}

static int smartdns_enter_monitor_mode(int argc, char *argv[], int no_deamon)
{
	char exec_path[PATH_MAX] = {0};

	setenv("SMARTDNS_RESTART_ON_CRASH", "1", 1);
	if (no_deamon == 1) {
		setenv("SMARTDNS_NO_DAEMON", "1", 1);
	}

	if( 0 != chdir(smartdns_exec_dir()) ) {
		tlog(TLOG_ERROR, "chdir failed, %s, %s", exec_path, strerror(errno));
		return -1;
	}
	if (readlink("/proc/self/exe", exec_path, sizeof(exec_path) - 1) > 0) {
		execv(exec_path, argv);
	} else {
		safe_strncpy(exec_path, argv[0], sizeof(exec_path));
		execvp(exec_path, argv);
	}

	tlog(TLOG_ERROR, "execv failed, %s, %s", exec_path, strerror(errno));
	return -1;
}

static int smartdns_init_workdir(void)
{
	smartdns_exec_dir();
	const char *smartdns_workdir = getenv("SMARTDNS_WORKDIR");

	if (smartdns_workdir != NULL) {
		if (chdir(smartdns_workdir) != 0) {
			fprintf(stderr, "chdir to %s failed: %s\n", smartdns_workdir, strerror(errno));
			return 1;
		}
	}

	return 0;
}

/* Protocol prefix for dns_server_type_t display */
#define _DNS_TYPE_PREFIX(t) \
	(((t) == DNS_SERVER_UDP) ? "udp://" : ((t) == DNS_SERVER_TCP) ? "tcp://" : \
	 ((t) == DNS_SERVER_TLS) ? "tls://" : ((t) == DNS_SERVER_HTTPS) ? "https://" : \
	 ((t) == DNS_SERVER_QUIC) ? "quic://" : ((t) == DNS_SERVER_HTTP3) ? "h3://" : "")

static const char *_action_to_string(enum domain_rule_action action)
{
	switch (action) {
	case DOMAIN_ACTION_ADDRESS: return "ADDRESS";
	case DOMAIN_ACTION_NAMESERVER: return "NAMESERVER";
	default: return "NONE";
	}
}

/**
 * Print the final answer of a chain. Shared by the cache-hit and the live
 * query paths. The asynchronous client pipeline does not report a per-server
 * round-trip time, so no ms value is printed.
 */
static void _print_chain_final(const struct domain_rule_resolve_chain *chain)
{
	if (chain->final_ips[0] != '\0') {
		if (chain->final_ttl > 0) {
			printf("%s (TTL=%u)", chain->final_ips, chain->final_ttl);
		} else {
			printf("%s", chain->final_ips);
		}
	} else if (chain->final_data[0] != '\0') {
		if (chain->final_ttl > 0) {
			printf("%s (TTL=%u)", chain->final_data, chain->final_ttl);
		} else {
			printf("%s", chain->final_data);
		}
	} else if (chain->final_cname[0] != '\0') {
		printf("CNAME -> %s", chain->final_cname);
	} else if (chain->final_rcode > 0) {
		printf("rcode=%d", chain->final_rcode);
	} else {
		printf("\xe6\x97\xa0\xe5\x93\x8d\xe5\xba\x94");
	}
	if (chain->soa_ttl > 0) {
		printf(" (SOA TTL=%u, minimum=%u)", chain->soa_ttl, chain->soa_minimum);
	}
}

/**
 * Print the full resolution chain from a domain_rule_resolve_chain struct.
 */
static void _print_resolve_chain(const struct domain_rule_resolve_chain *chain)
{
	printf("RESULT:\n-------------------------\n");
	printf("%s -> [%s] -> %s", chain->domain, chain->rule_name, _action_to_string(chain->action));

	switch (chain->action) {
	case DOMAIN_ACTION_ADDRESS:
		printf(" -> [\xe6\x9c\x80\xe7\xbb\x88\xe8\xbf\x94\xe5\x9b\x9e\xe7\xbb\x93\xe6\x9e\x9c] \xe9\x9d\x99\xe6\x80\x81\xe5\x9c\xb0\xe5\x9d\x80");
		break;
	case DOMAIN_ACTION_NAMESERVER:
	case DOMAIN_ACTION_NONE:
		if (chain->server_num > 0) {
			printf(" -> %s (", chain->group_name);
			for (int i = 0; i < chain->server_num; i++) {
				if (i > 0) printf(" ");
				printf("%s", chain->servers[i]);
			}
			printf(")");
		}
		if (chain->cache_hit) {
			printf(" -> [\xe7\xbc\x93\xe5\xad\x98\xe5\x91\xbd\xe4\xb8\xad] ");
			_print_chain_final(chain);
		} else if (chain->query_result_num > 0) {
			printf(" -> [\xe8\x81\x9a\xe5\x90\x88\xe6\x9f\xa5\xe8\xaf\xa2\xe7\xbb\x93\xe6\x9e\x9c]\n");
			for (int i = 0; i < chain->query_result_num; i++) {
				const struct dns_server_query_result *qr = &chain->query_results[i];
				if (qr->rcode < 0) {
					printf("    %s: \xe8\xb6\x85\xe6\x97\xb6/\xe5\xa4\xb1\xe8\xb4\xa5\n", qr->server);
				} else if (qr->rcode != 0) {
					printf("    %s: rcode=%d\n", qr->server, qr->rcode);
				} else if (qr->ip_count > 0) {
					printf("    %s: %s TTL=%u\n", qr->server, qr->ips, qr->ttl);
				} else if (qr->cname[0] != '\0') {
					printf("    %s: CNAME -> %s\n", qr->server, qr->cname);
				} else {
					printf("    %s: \xe7\xa9\xba\xe5\xba\x94\xe7\xad\x94\n", qr->server);
				}
			}
			printf(" -> [\xe6\x9c\x80\xe7\xbb\x88\xe8\xbf\x94\xe5\x9b\x9e\xe7\xbb\x93\xe6\x9e\x9c] ");
			_print_chain_final(chain);
		} else if (chain->server_num > 0) {
			/* The pipeline reports a failed exchange only as the aggregate
			 * rcode, so an all-timeout query has no per-server rows. */
			printf(" -> [\xe6\x97\xa0\xe4\xb8\x8a\xe6\xb8\xb8\xe5\xba\x94\xe7\xad\x94]");
		} else {
			printf(" -> [\xe6\x9c\xaa\xe9\x85\x8d\xe7\xbd\xae\xe4\xb8\x8a\xe6\xb8\xb8\xe6\x9c\x8d\xe5\x8a\xa1\xe5\x99\xa8]");
		}
		break;
	}

	printf("\n-------------------------\n");
}

static int _smartdns_trace_domain_rule(const char *domain, int qtype, int clear_cache, int query_all_servers);

/**
 * CLI: check which rule a domain matches, show the full resolution chain.
 * Returns 0 on success (caller should return/exit).
 */
static int _smartdns_check_domain_rule(const char *domain, int clear_cache, int query_all_servers, int qtype)
{
	/* Show loaded geosite data sources */
	struct geosite_dat *dat = NULL;
	unsigned long _gi = 0;
	printf("FILE:\n");
	hash_for_each(geosite_dat_table.dats, _gi, dat, node)
	{
		if (!dat->is_url) {
			printf("  %s: %s\n", dat->name, dat->file);
		}
	}
	printf("URL:\n");
	hash_for_each(geosite_dat_table.dats, _gi, dat, node)
	{
		if (dat->is_url) {
			printf("  %s: %s -> %s\n", dat->name, dat->url, dat->file);
		}
	}

	/* Suppress download logs for clean CLI output (errors still visible) */
	tlog_level saved_level = tlog_getlevel();
	tlog_setlevel(TLOG_ERROR);

	/* Ensure URL-based geosite files are downloaded before checking. Cached
	 * sources are used as-is, so only a first run (or a new source) touches
	 * the network; progress is printed then so it does not look like a hang. */
	geosite_sync_set_progress(1);
	geosite_download_url_files_sync();
	geosite_sync_set_progress(0);

	tlog_setlevel(saved_level);

	/* Rule match, per-server replies and the final answer all come from one
	 * query through the real server pipeline (all upstream types, cache,
	 * speed check, response_mode), so the CLI cannot drift from the runtime
	 * behaviour or from the WebUI. */
	printf("\n");
	fflush(stdout);
	return _smartdns_trace_domain_rule(domain, qtype, clear_cache, query_all_servers);
}

/* Extract a "key=value" style token from an event detail string. */
static void _trace_token(const char *detail, const char *key, char *out, size_t out_len)
{
	const char *pos = strstr(detail, key);
	size_t len = 0;

	out[0] = '\0';
	if (pos == NULL) {
		return;
	}
	pos += strlen(key);
	while (pos[len] != '\0' && pos[len] != ' ' && pos[len] != ',' && len + 1 < out_len) {
		out[len] = pos[len];
		len++;
	}
	out[len] = '\0';
}

/* ---- trace graph model -------------------------------------------------
 * The event list is linear, but execution is not: subrequests
 * (cname/dns64) fork a new segment, post actions (ipset/nftset) are
 * side effects hanging off the result, and upstream replies fan out in
 * parallel and join at the answer. Both renderers (DOT and terminal)
 * derive from this single node/edge model. */
#define TRACE_GRAPH_MAX_NODES 64

enum trace_gnode_kind {
	TG_ROOT = 0,
	TG_MAIN,     /* on the main path */
	TG_SIDE,     /* side effect: branches off, never advances the main path */
	TG_UPSTREAM, /* one upstream server reply: branches off, joins at the answer */
};

struct trace_gnode {
	/* Labels must be able to hold a whole event detail: the DOT output is
	 * compared against (and consumed alongside) the event list, so clipping
	 * here made the two disagree for long ipset/nftset/IPv6 lists. The
	 * terminal renderer clips to the box width anyway (_tg_textw). */
	char l1[256];
	char l2[256];
	int kind;
	int parent; /* node index, -1 for root */
	int join;   /* upstream only: node index of the answer it joins into */
};

struct trace_graph {
	struct trace_gnode nodes[TRACE_GRAPH_MAX_NODES];
	int num;
};

static void _trace_graph_add(struct trace_graph *g, int kind, int parent, const char *l1, const char *l2)
{
	struct trace_gnode *node = NULL;

	if (g->num >= TRACE_GRAPH_MAX_NODES) {
		return;
	}
	node = &g->nodes[g->num++];
	node->kind = kind;
	node->parent = parent;
	node->join = -1;
	snprintf(node->l1, sizeof(node->l1), "%s", l1);
	snprintf(node->l2, sizeof(node->l2), "%s", l2 != NULL ? l2 : "");
}

static void _trace_graph_build(const struct domain_rule_resolve_chain *chain, struct trace_graph *g)
{
	int event_node[RULE_TRACE_MAX_EVENTS];
	int pending_up[TRACE_GRAPH_MAX_NODES];
	int pending_num = 0;
	int last_answer = -1;
	int i = 0;

	g->num = 0;
	for (i = 0; i < RULE_TRACE_MAX_EVENTS; i++) {
		event_node[i] = -1;
	}
	_trace_graph_add(g, TG_ROOT, -1, chain->domain, "");

	/* Edges come from the explicit role/parent recorded by the core: no
	 * structural heuristics here anymore. */
	for (i = 0; i < chain->trace_event_num && i < RULE_TRACE_MAX_EVENTS; i++) {
		const struct rule_trace_event_info *event = &chain->trace_events[i];
		char token[256];
		int parent = 0;
		int node_idx = 0;

		if (event->role == RULE_TRACE_ROLE_MATCH) {
			continue;
		}

		if (event->parent >= 0 && event->parent < i && event_node[event->parent] >= 0) {
			parent = event_node[event->parent];
		}

		token[0] = '\0';
		switch (event->role) {
		case RULE_TRACE_ROLE_SERVER:
			_trace_graph_add(g, TG_UPSTREAM, parent, "server", event->detail);
			node_idx = g->num - 1;
			if (pending_num < TRACE_GRAPH_MAX_NODES) {
				pending_up[pending_num++] = node_idx;
			}
			break;
		case RULE_TRACE_ROLE_POST:
			_trace_graph_add(g, TG_SIDE, parent, event->action, event->detail);
			node_idx = g->num - 1;
			break;
		case RULE_TRACE_ROLE_ANSWER:
			_trace_token(event->detail, "ips=", token, sizeof(token));
			if (token[0] == '\0') {
				/* non-IP record types: show the rdata text after "rdata="
				 * (it runs to the end of the detail string) */
				const char *rd = strstr(event->detail, "rdata=");
				if (rd != NULL && rd[6] != '\0') {
					snprintf(token, sizeof(token), "%s", rd + 6);
				}
			}
			if (token[0] == '\0' && strstr(event->detail, "has_soa=1") != NULL) {
				snprintf(token, sizeof(token), "SOA");
			}
			_trace_graph_add(g, TG_MAIN, parent, "answer", token[0] != '\0' ? token : "no ip");
			node_idx = g->num - 1;
			last_answer = node_idx;
			while (pending_num > 0) {
				pending_num--;
				g->nodes[pending_up[pending_num]].join = node_idx;
			}
			break;
		default:
			if (strcmp(event->action, "nameserver") == 0) {
				_trace_token(event->detail, "group=", token, sizeof(token));
				_trace_graph_add(g, TG_MAIN, parent, "nameserver", token);
			} else if (strcmp(event->action, "cname") == 0) {
				_trace_token(event->detail, "rewrite to ", token, sizeof(token));
				_trace_graph_add(g, TG_MAIN, parent, "cname", token);
			} else {
				/* Every other main-path action carries its effective value in
				 * the detail (address/srv/txt/https answers, speed-check and
				 * response-mode modes, flag effects); show it under the node. */
				const char *l2 = event->detail;
				if (strncmp(l2, "answer: ", 8) == 0) {
					l2 += 8;
				}
				_trace_graph_add(g, TG_MAIN, parent, event->action, l2);
			}
			node_idx = g->num - 1;
			break;
		}

		event_node[i] = node_idx;
	}

	/* Replies that arrive after the answer was recorded (query-all-servers
	 * keeps collecting results) still join that answer in the drawing. */
	if (last_answer >= 0) {
		while (pending_num > 0) {
			pending_num--;
			g->nodes[pending_up[pending_num]].join = last_answer;
		}
	}
}

/* ---- DOT renderer ------------------------------------------------------ */
static void _smartdns_print_trace_graph_dot(const struct trace_graph *g)
{
	int i = 0;

	printf("  graph (dot):\n");
	printf("  digraph trace {\n    rankdir=LR;\n    node [shape=box, style=rounded];\n");
	for (i = 0; i < g->num; i++) {
		const struct trace_gnode *node = &g->nodes[i];
		if (node->l2[0] != '\0') {
			printf("    n%d [label=\"%s\\n%s\"];\n", i, node->l1, node->l2);
		} else {
			printf("    n%d [label=\"%s\"];\n", i, node->l1);
		}
	}
	for (i = 1; i < g->num; i++) {
		const struct trace_gnode *node = &g->nodes[i];
		if (node->kind == TG_SIDE) {
			printf("    n%d -> n%d [style=dashed, label=\"side effect\"];\n", node->parent, i);
		} else {
			printf("    n%d -> n%d;\n", node->parent, i);
		}
		if (node->join >= 0) {
			printf("    n%d -> n%d;\n", i, node->join);
		}
	}
	printf("  }\n");
}

/* ---- terminal renderer ---------------------------------------------------
 * Top-down layered boxes drawn with unicode line characters. The main
 * path runs down lane 0; every branch node (side effect, upstream reply)
 * gets its own band stacked in lane 1 beside its parent, reached by an
 * elbow from the parent and, for upstream replies, joining back into
 * the answer below. */
#define TG_MAX_W 116
#define TG_MAX_H 240
#define TG_LANE_GAP 3

static uint32_t _tg_canvas[TG_MAX_H][TG_MAX_W];

static void _tg_put(int y, int x, uint32_t c)
{
	if (y >= 0 && y < TG_MAX_H && x >= 0 && x < TG_MAX_W) {
		_tg_canvas[y][x] = c;
	}
}

static uint32_t _tg_get(int y, int x)
{
	if (y >= 0 && y < TG_MAX_H && x >= 0 && x < TG_MAX_W) {
		return _tg_canvas[y][x];
	}
	return ' ';
}

static void _tg_textn(int y, int x, const char *text, int maxlen)
{
	int i = 0;
	for (i = 0; text[i] != '\0' && i < maxlen; i++) {
		_tg_put(y, x + i, (unsigned char)text[i]);
	}
}

static int _tg_textw(const char *text)
{
	int len = 0;
	while (text[len] != '\0' && len < 48) {
		len++;
	}
	return len;
}

static void _smartdns_print_trace_graph_term(const struct trace_graph *g)
{
	int band[TRACE_GRAPH_MAX_NODES];
	int lane[TRACE_GRAPH_MAX_NODES];
	int bw[TRACE_GRAPH_MAX_NODES]; /* box total width */
	int bh[TRACE_GRAPH_MAX_NODES]; /* box total height */
	int bx[TRACE_GRAPH_MAX_NODES];
	int by[TRACE_GRAPH_MAX_NODES];
	int band_h[TRACE_GRAPH_MAX_NODES + 8];
	int band_y[TRACE_GRAPH_MAX_NODES + 8];
	int lane_w[4] = {0, 0, 0, 0};
	int lane_x[4] = {0, 0, 0, 0};
	int nband = 0;
	int width = 0;
	int height = 0;
	int i = 0;
	int j = 0;

	/* layout: main nodes take sequential bands; each branch child of a
	 * main node takes its own stack band right below the parent's band
	 * block; a branch of a branch shares its parent's band, one lane in */
	{
		int cursor = 0;
		for (i = 0; i < g->num; i++) {
			band[i] = -1;
			lane[i] = 0;
			bh[i] = (g->nodes[i].l2[0] != '\0') ? 4 : 3;
		}
		for (i = 0; i < g->num; i++) {
			if (g->nodes[i].kind != TG_ROOT && g->nodes[i].kind != TG_MAIN) {
				continue;
			}
			band[i] = cursor++;
			/* branch children of this main node, in node order */
			for (j = 0; j < g->num; j++) {
				if ((g->nodes[j].kind == TG_SIDE || g->nodes[j].kind == TG_UPSTREAM) &&
					g->nodes[j].parent == i) {
					band[j] = cursor++;
					lane[j] = 1;
					/* side children of this branch node share its band */
					{
						int k = 0;
						for (k = 0; k < g->num; k++) {
							if (g->nodes[k].kind == TG_SIDE && g->nodes[k].parent == j) {
								band[k] = band[j];
								lane[k] = 2;
							}
						}
					}
				}
			}
		}
		nband = cursor;
		/* safety net: never leave a node unplaced, whatever shape
		 * future events take */
		for (i = 0; i < g->num; i++) {
			if (band[i] < 0) {
				band[i] = nband++;
				lane[i] = 0;
			}
		}
	}

	/* geometry */
	for (i = 0; i < g->num; i++) {
		int t = _tg_textw(g->nodes[i].l1);
		int t2 = _tg_textw(g->nodes[i].l2);
		if (t2 > t) {
			t = t2;
		}
		bw[i] = t + 4;
		if (bw[i] > lane_w[lane[i]]) {
			lane_w[lane[i]] = bw[i];
		}
		if (bh[i] > band_h[band[i]]) {
			band_h[band[i]] = bh[i];
		}
	}
	for (i = 1; i < 4; i++) {
		lane_x[i] = lane_x[i - 1] + (lane_w[i - 1] > 0 ? lane_w[i - 1] + TG_LANE_GAP : 0);
	}
	width = lane_x[3] + lane_w[3];
	if (width > TG_MAX_W) {
		/* Never push boxes off the canvas: trim the widest lane by the
		 * overflow and re-lay the axes; box text is clipped to the box. */
		int excess = width - TG_MAX_W;
		int widest = 0;
		for (i = 1; i < 4; i++) {
			if (lane_w[i] > lane_w[widest]) {
				widest = i;
			}
		}
		lane_w[widest] = lane_w[widest] > excess + 12 ? lane_w[widest] - excess : 12;
		for (i = 1; i < 4; i++) {
			lane_x[i] = lane_x[i - 1] + (lane_w[i - 1] > 0 ? lane_w[i - 1] + TG_LANE_GAP : 0);
		}
		width = lane_x[3] + lane_w[3];
		if (width > TG_MAX_W) {
			width = TG_MAX_W;
		}
	}
	{
		int y = 0;
		for (i = 0; i < nband; i++) {
			band_y[i] = y;
			y += band_h[i] + 1;
		}
		height = y - 1;
		if (height > TG_MAX_H) {
			height = TG_MAX_H;
		}
	}
	for (i = 0; i < g->num; i++) {
		/* center each box on its lane axis so vertical edges land
		 * exactly on box centers up and down the lane */
		if (bw[i] > lane_w[lane[i]]) {
			bw[i] = lane_w[lane[i]];
		}
		bx[i] = lane_x[lane[i]] + (lane_w[lane[i]] - bw[i]) / 2;
		by[i] = band_y[band[i]];
	}

	for (i = 0; i < TG_MAX_H; i++) {
		for (j = 0; j < TG_MAX_W; j++) {
			_tg_canvas[i][j] = ' ';
		}
	}

	/* edges */
	for (i = 1; i < g->num; i++) {
		const struct trace_gnode *node = &g->nodes[i];
		int p = node->parent;
		int pcx = bx[p] + bw[p] / 2;
		int pbot = by[p] + bh[p] - 1;
		int ccx = bx[i] + bw[i] / 2;

		if (lane[i] == 0) {
			int y = 0;
			for (y = pbot + 1; y < by[i]; y++) {
				_tg_put(y, pcx, 0x2502);
			}
			_tg_put(by[i] - 1, pcx, 0x25BC);
		} else if (band[i] == band[p]) {
			int midy = by[i] + 1;
			int x = 0;
			for (x = bx[p] + bw[p]; x < bx[i] - 1; x++) {
				_tg_put(midy, x, 0x2500);
			}
			_tg_put(midy, bx[i] - 1, 0x25B6);
		} else {
			/* elbow via the rail column in the gap left of lane 1 */
			int railx = lane_x[1] - 1;
			int crow = pbot + 1;
			int y = 0;
			int x = 0;
			for (x = pcx + 1; x < railx; x++) {
				if (_tg_get(crow, x) == ' ') {
					_tg_put(crow, x, 0x2500);
				}
			}
			if (_tg_get(crow, pcx) == 0x2502) {
				_tg_put(crow, pcx, 0x251C);
			}
			_tg_put(crow, railx, 0x2510);
			for (y = crow + 1; y < by[i] - 1; y++) {
				if (_tg_get(y, railx) == ' ') {
					_tg_put(y, railx, 0x2502);
				}
			}
			_tg_put(by[i] - 1, railx, 0x2514);
			for (x = railx + 1; x < ccx; x++) {
				if (_tg_get(by[i] - 1, x) == ' ') {
					_tg_put(by[i] - 1, x, 0x2500);
				}
			}
			_tg_put(by[i] - 1, ccx, 0x25BC);
		}

		if (node->join >= 0) {
			int t = node->join;
			int tcx = bx[t] + bw[t] / 2;
			int crow = by[t] - 1;
			int y = 0;
			int x = 0;
			for (y = by[i] + bh[i]; y < crow; y++) {
				if (_tg_get(y, ccx) == ' ') {
					_tg_put(y, ccx, 0x2502);
				}
			}
			for (x = tcx + 1; x < ccx; x++) {
				if (_tg_get(crow, x) == ' ') {
					_tg_put(crow, x, 0x2500);
				}
			}
			if (ccx > tcx) {
				_tg_put(crow, ccx, 0x2518);
			}
		}
	}

	/* boxes on top of the edges */
	for (i = 0; i < g->num; i++) {
		int x0 = bx[i];
		int y0 = by[i];
		int w = bw[i];
		int h = bh[i];
		int x = 0;
		int y = 0;
		_tg_put(y0, x0, 0x250C);
		_tg_put(y0, x0 + w - 1, 0x2510);
		_tg_put(y0 + h - 1, x0, 0x2514);
		_tg_put(y0 + h - 1, x0 + w - 1, 0x2518);
		for (x = 1; x < w - 1; x++) {
			_tg_put(y0, x0 + x, 0x2500);
			_tg_put(y0 + h - 1, x0 + x, 0x2500);
		}
		for (y = 1; y < h - 1; y++) {
			_tg_put(y0 + y, x0, 0x2502);
			_tg_put(y0 + y, x0 + w - 1, 0x2502);
			/* boxes occlude edges passing behind them */
			for (x = 1; x < w - 1; x++) {
				_tg_put(y0 + y, x0 + x, ' ');
			}
		}
		_tg_textn(y0 + 1, x0 + 2, g->nodes[i].l1, w - 4);
		if (g->nodes[i].l2[0] != '\0') {
			_tg_textn(y0 + 2, x0 + 2, g->nodes[i].l2, w - 4);
		}
	}

	printf("  graph (terminal):\n");
	for (i = 0; i < height; i++) {
		char line[TG_MAX_W * 4 + 8];
		int pos = 0;
		int last = -1;
		for (j = 0; j < width; j++) {
			if (_tg_canvas[i][j] != ' ') {
				last = j;
			}
		}
		if (last < 0) {
			continue;
		}
		pos += snprintf(line + pos, sizeof(line) - pos, "  ");
		for (j = 0; j <= last; j++) {
			uint32_t c = _tg_canvas[i][j];
			if (c < 0x80) {
				line[pos++] = (char)c;
			} else {
				line[pos++] = (char)(0xE0 | (c >> 12));
				line[pos++] = (char)(0x80 | ((c >> 6) & 0x3F));
				line[pos++] = (char)(0x80 | (c & 0x3F));
			}
		}
		line[pos] = '\0';
		printf("%s\n", line);
	}
}

static void *_smartdns_trace_server_thread(void *arg)
{
	(void)arg;
	_smartdns_run();
	return NULL;
}

static int _smartdns_trace_domain_rule(const char *domain, int qtype, int clear_cache, int query_all_servers)
{
	pthread_t server_thread = 0;
	int server_thread_started = 0;
	struct domain_rule_resolve_chain chain;
	int i = 0;
	int ret = -1;

	/* Trace shares the query pipeline of the server but, like
	 * --check-domain-rule, must not require exclusive access to the listen
	 * addresses: skip all binds so it works beside a running instance and
	 * without root. */
	dns_server_set_no_bind(1);

	if (_smartdns_init_pre() != 0) {
		fprintf(stderr, "init failed.\n");
		goto errout;
	}

	if (_smartdns_init() != 0) {
		fprintf(stderr, "init failed.\n");
		goto errout;
	}

	if (pthread_create(&server_thread, NULL, _smartdns_trace_server_thread, NULL) != 0) {
		fprintf(stderr, "start server thread failed.\n");
		goto errout;
	}
	server_thread_started = 1;

	/* give the server loop a moment to come up */
	usleep(300 * 1000);

	if (dns_server_trace_domain(domain, qtype, &chain, clear_cache, query_all_servers) != 0) {
		printf("RESULT:\n-------------------------\n%s -> [PASS] -> NONE -> check failed\n-------------------------\n",
			   domain);
		fflush(stdout);
		goto errout;
	}

	_print_resolve_chain(&chain);
	printf("\n");

	printf("TRACE #%u: %s (rule: %s, pattern: %s)\n-------------------------\n", chain.trace_id, chain.domain,
		   chain.rule_name, chain.matched_pattern[0] != '\0' ? chain.matched_pattern : "-");
	for (i = 0; i < chain.trace_event_num; i++) {
		const struct rule_trace_event_info *event = &chain.trace_events[i];
		printf("  %2d. [%s] %s%s rule=%s | %s\n", i + 1, event->stage, event->action,
			   event->terminate ? " (end)" : "", event->rule_name[0] != '\0' ? event->rule_name : "-",
			   event->detail);
	}
	printf("-------------------------\n  final: rcode=%d ips=%s TTL=%u\n", chain.final_rcode,
		   chain.final_ips[0] != '\0' ? chain.final_ips : "-", chain.final_ttl);
	if (chain.soa_ttl > 0) {
		printf("  soa: ttl=%u minimum=%u\n", chain.soa_ttl, chain.soa_minimum);
	}
	{
		struct trace_graph graph;
		_trace_graph_build(&chain, &graph);
		_smartdns_print_trace_graph_dot(&graph);
		_smartdns_print_trace_graph_term(&graph);
	}
	fflush(stdout);
	ret = 0;

errout:
	/* Stop the server loop and tear everything down before returning to
	 * main(): leaving the detached thread (and the plugin) alive while
	 * main() exits races the process teardown (tlog / config / plugin) and
	 * segfaults. */
	dns_server_stop();
	if (server_thread_started) {
		pthread_join(server_thread, NULL);
	}
	_smartdns_exit();
	return ret;
}

#ifdef TEST

static smartdns_post_func _smartdns_post = NULL;
static void *_smartdns_post_arg = NULL;

int smartdns_reg_post_func(smartdns_post_func func, void *arg)
{
	_smartdns_post = func;
	_smartdns_post_arg = arg;
	return 0;
}

#define smartdns_test_notify(retval) smartdns_test_notify_func(fd_notify, retval)
static void smartdns_test_notify_func(int fd_notify, uint64_t retval)
{
	int unused __attribute__((unused));
	/* notify parent kickoff */
	if (fd_notify > 0) {
		unused = write(fd_notify, &retval, sizeof(retval));
	}

	if (_smartdns_post != NULL) {
		_smartdns_post(_smartdns_post_arg);
	}
}

#define smartdns_close_allfds()                                                                                        \
	if (no_close_allfds == 0) {                                                                                        \
		close_all_fd(fd_notify);                                                                                       \
	}

int smartdns_test_main(int argc, char *argv[], int fd_notify, int no_close_allfds)
#else
#define smartdns_test_notify(retval)
#define smartdns_close_allfds() close_all_fd(-1)
int smartdns_main(int argc, char *argv[])
#endif
{
	int ret = 0;
	int is_run_as_daemon = 1;
	int opt = 0;
	char config_file[MAX_LINE_LEN];
	char pid_file[MAX_LINE_LEN];
	int is_pid_file_set = 0;
	int signal_ignore = 0;
	int config_check_only = 0;
	const char *check_file = NULL;
	const char *check_content = NULL;
	int restart_when_crash = getpid() == 1 ? 1 : 0;
	sigset_t empty_sigblock;
	struct stat sb;

	static struct option long_options[] = {{"cache-print", required_argument, NULL, 256},
										   {"is-quic-supported", no_argument, NULL, 257},
										   {"check-domain-rule", required_argument, NULL, 258},
										   {"clear-cache", no_argument, NULL, 259},
										   {"query-all-servers", no_argument, NULL, 260},
										   {"check-record-type", required_argument, NULL, 261},
										   {"internal-check-config-file", required_argument, NULL, 262},
										   {"internal-check-config-content", required_argument, NULL, 263},
										   {"help", no_argument, NULL, 'h'},
										   {NULL, 0, NULL, 0}};

	if (smartdns_init_workdir() != 0) {
		return 1;
	}

	safe_strncpy(config_file, SMARTDNS_CONF_FILE, MAX_LINE_LEN);

	if (stat("/run", &sb) == 0 && S_ISDIR(sb.st_mode)) {
		safe_strncpy(pid_file, SMARTDNS_PID_FILE, MAX_LINE_LEN);
	} else {
		safe_strncpy(pid_file, SMARTDNS_LEGACY_PID_FILE, MAX_LINE_LEN);
	}

	/* patch for Asus router:  unblock all signal*/
	sigemptyset(&empty_sigblock);
	sigprocmask(SIG_SETMASK, &empty_sigblock, NULL);
	smartdns_close_allfds();

	/* getopt state is global; reset it so in-process/forked test starts parse their own argv */
	optind = 0;

	while ((opt = getopt_long(argc, argv, "fhtc:p:SvxN:R", long_options, NULL)) != -1) {
		switch (opt) {
		case 'f':
			is_run_as_daemon = 0;
			break;
		case 't':
			config_check_only = 1;
			break;
		case 'c':
			if (full_path(config_file, sizeof(config_file), optarg) != 0) {
				snprintf(config_file, sizeof(config_file), "%s", optarg);
			}
			break;
		case 'p':
			if (strncmp(optarg, "-", 2) == 0 || full_path(pid_file, sizeof(pid_file), optarg) != 0) {
				snprintf(pid_file, sizeof(pid_file), "%s", optarg);
				is_pid_file_set = 1;
			}
			break;
		case 'R':
			restart_when_crash = 1;
			break;
		case 'S':
			signal_ignore = 1;
			break;
		case 'x':
			verbose_screen = 1;
			break;
		case 'v':
			_show_version();
			return 0;
			break;
#ifdef DEBUG
		case 'N':
			return dns_packet_debug(optarg);
#endif
		case 'h':
			_help();
			return 0;
		case 256:
			tlog_set_early_printf(1, 1, 1);
			return dns_cache_print(optarg);
			break;
		case 257:
			if (dns_is_quic_supported() == 0) {
				fprintf(stdout, "quic is not supported.\n");
				return 1;
			} else {
				fprintf(stdout, "quic is supported.\n");
				return 0;
			}
			return 0;
			break;
		case 258:
			check_domain_rule_name = optarg;
			break;
		case 259:
			check_domain_rule_clear_cache = 1;
			break;
		case 260:
			check_domain_rule_query_all_servers = 1;
			break;
		case 262:
			check_file = optarg;
			break;
		case 263:
			check_content = optarg;
			break;
		case 261:
			check_domain_record_type = optarg;
			break;
		default:
			fprintf(stderr, "unknown option, please run %s -h for help.\n", argv[0]);
			return 1;
		}
	}

	if ((check_file != NULL || check_content != NULL) &&
		getenv("SMARTDNS_INTERNAL_CONFIG_CHECK") == NULL) {
		fprintf(stderr, "internal configuration check option\n");
		return 1;
	}
	if (((check_file != NULL || check_content != NULL) && !config_check_only) ||
		conf_set_check_overlay(check_file, check_content) != 0) {
		fprintf(stderr, "candidate checks require -t and both --internal-check-config-file and --internal-check-config-content.\n");
		return 1;
	}

	if (getenv("SMARTDNS_RESTART_ON_CRASH") != NULL) {
		restart_when_crash = 1;
		unsetenv("SMARTDNS_RESTART_ON_CRASH");
	}

	if (getenv("SMARTDNS_NO_DAEMON") != NULL) {
		is_run_as_daemon = 0;
		unsetenv("SMARTDNS_NO_DAEMON");
	}

	/* started by systemd, do not restart when crash */
	if (getenv("INVOCATION_ID") != NULL) {
		restart_when_crash = 0;
	}

	smartdns_run_monitor_ret init_ret = _smartdns_run_monitor(restart_when_crash, is_run_as_daemon);
	if (init_ret != SMARTDNS_RUN_MONITOR_OK) {
		if (init_ret == SMARTDNS_RUN_MONITOR_EXIT) {
			return _smartdns_monitor_child_status;
		}
		return 1;
	}

	srand(time(NULL));

	tlog_set_early_printf(1, 1, 1);
	tlog_reg_early_printf_output_callback(_smartdns_tlog_output_syslog_callback, 1, NULL);

	dns_server_prepare_start();
	ret = dns_server_load_conf(config_file);
	if (ret != 0) {
		fprintf(stderr, "load config failed.\n");
		goto errout;
	}

	/* Config check mode - test config and exit */
	if (config_check_only) {
		if (check_file != NULL && !conf_check_overlay_was_used()) {
			fprintf(stderr, "candidate file is not included by the main configuration.\n");
			dns_server_load_exit();
			return 1;
		}
		fprintf(stdout, "configuration test is successful.\n");
		dns_server_load_exit();
		return 0;
	}

	/* Check domain rule - exit after check, no need to start server */
	if (check_domain_rule_name != NULL) {
		int check_qtype = _smartdns_parse_record_type(check_domain_record_type);
		if (check_domain_record_type != NULL && check_qtype == 0) {
			printf("unknown record type %s, supported: A AAAA CNAME NS MX SRV TXT SOA PTR HTTPS\n",
				   check_domain_record_type);
			return 1;
		}
		/* Register the crash handlers early: the normal server path registers
		 * them further down, which the check/trace path never reaches, and an
		 * unhandled SIGSEGV would leave no backtrace at all. */
		if (signal_ignore == 0) {
			_reg_signal();
		}
		return _smartdns_check_domain_rule(check_domain_rule_name, check_domain_rule_clear_cache,
										   check_domain_rule_query_all_servers, check_qtype);
	}

	/* started by systemd, do not restart when crash */
	if (getenv("INVOCATION_ID") != NULL) {
		dns_conf.dns_restart_on_crash = 0;
	}

	if (dns_conf.dns_restart_on_crash && restart_when_crash == 0) {
		return smartdns_enter_monitor_mode(argc, argv, dns_conf.dns_no_daemon || !is_run_as_daemon);
	}

	if (dns_conf.dns_no_daemon || restart_when_crash) {
		is_run_as_daemon = 0;
	}

	if (is_run_as_daemon) {
		int child_status = -1;
		switch (daemon_run(&child_status)) {
		case DAEMON_RET_CHILD_OK:
			break;
		case DAEMON_RET_PARENT_OK: {
			if (child_status != 0 && child_status != -3) {
				_smartdns_print_error_tip();
			}

			return child_status;
		} break;
		case DAEMON_RET_ERR:
		default:
			fprintf(stderr, "run daemon failed.\n");
			goto errout;
		}
	}

	if (signal_ignore == 0) {
		_reg_signal();
	}

	if (is_pid_file_set == 0) {
		char pid_file_path[MAX_LINE_LEN];
		safe_strncpy(pid_file_path, pid_file, MAX_LINE_LEN);
		dir_name(pid_file_path);

		if (access(pid_file_path, W_OK) != 0) {
			dns_conf.dns_no_pidfile = 1;
		}
	}

	if (strncmp(pid_file, "-", 2) != 0 && dns_conf.dns_no_pidfile == 0 && create_pid_file(pid_file) != 0) {
		ret = -3;
		goto errout;
	}

	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, _sig_exit);
	signal(SIGTERM, _sig_exit);

	ret = _smartdns_init_pre();
	if (ret != 0) {
		fprintf(stderr, "smartdns init failed.\n");
		goto errout;
	}

	drop_root_privilege();

	ret = _smartdns_init();
	if (ret != 0) {
		usleep(100000);
		goto errout;
	}

	if (is_run_as_daemon) {
		ret = daemon_kickoff(0, dns_conf.log_console | dns_conf.audit_console | verbose_screen);
		if (ret != 0) {
			goto errout;
		}
	} else if (dns_conf.log_console == 0 && dns_conf.audit_console == 0 && verbose_screen == 0) {
		daemon_close_stdfds();
	}

	smartdns_test_notify(1);
	/* dns_server_init may have reset the run flag after an early SIGTERM. */
	ret = (restart_when_crash && exit_stop) ? 0 : _smartdns_run();
	if (exit_signal != 0) {
		tlog(TLOG_INFO, "stop smartdns by signal %d", (int)exit_signal);
	}
	if (ret == 0 && exit_status != 0) {
		ret = exit_status;
	}

	if (exit_restart == 0) {
		tlog(TLOG_INFO, "smartdns exit...");
		_smartdns_exit();
	} else {
		tlog(TLOG_INFO, "smartdns restart...");
		_smartdns_exit();
		if (restart_when_crash == 0) {
			execve(argv[0], argv, environ);
		} else if (ret == 0 && !exit_stop) {
			return SMARTDNS_RESTART_CODE;
		}
	}
	return ret;
errout:
	if (is_run_as_daemon) {
		daemon_kickoff(ret, dns_conf.log_console | dns_conf.audit_console | verbose_screen);
	} else if (dns_conf.log_console == 0 && dns_conf.audit_console == 0 && verbose_screen == 0) {
		_smartdns_print_error_tip();
	}
	smartdns_test_notify(2);
	_smartdns_exit();
	return ret;
}

int smartdns_server_run(const char *config_file)
{
	int ret = -1;

	dns_server_prepare_start();
	ret = dns_server_load_conf(config_file);
	if (ret != 0) {
		fprintf(stderr, "load config failed.\n");
		goto errout;
	}

	ret = _smartdns_init_pre();
	if (ret != 0) {
		fprintf(stderr, "init failed.\n");
		goto errout;
	}

	ret = _smartdns_init();
	if (ret != 0) {
		fprintf(stderr, "init failed.\n");
		goto errout;
	}

	ret = _smartdns_run();
	if (ret != 0) {
		fprintf(stderr, "run failed.\n");
		goto errout;
	}

	_smartdns_exit();
	tlog(TLOG_INFO, "smartdns exit...");
	return ret;
errout:
	_smartdns_exit();
	return -1;
}

int smartdns_server_stop(void)
{
	dns_server_stop();
	return 0;
}
