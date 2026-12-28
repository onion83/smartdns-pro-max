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

#include "group.h"
#include "client_rule.h"
#include "dns_conf_group.h"
#include "domain_rule.h"
#include "smartdns/lib/stringutil.h"

#include <getopt.h>
#include <stdlib.h>
#include <string.h>

int _config_prescan_group_option(int argc, char *argv[], const char *shortopts, const struct option *long_options,
								 char *group_buf, size_t group_buf_size, int *found)
{
	int opt = 0;
	int ret = 0;
	char **argv_copy = NULL;
	char *shortopts_buf = NULL;

	*found = 0;
	if (argc <= 1) {
		return 0;
	}

	argv_copy = calloc((size_t)argc + 1, sizeof(*argv_copy));
	if (argv_copy == NULL) {
		return -1;
	}
	size_t short_len = strlen(shortopts);
	shortopts_buf = malloc(short_len + 2);
	if (shortopts_buf == NULL) {
		free(argv_copy);
		return -1;
	}
	shortopts_buf[0] = ':';
	memcpy(shortopts_buf + 1, shortopts, short_len + 1);
	memcpy(argv_copy, argv, (size_t)argc * sizeof(*argv_copy));

	conf_getopt_reset();
	opterr = 0;
	while ((opt = getopt_long_only(argc, argv_copy, shortopts_buf, long_options, NULL)) != -1) {
		if (opt == ':' && optopt == 'g') {
			ret = -1;
			continue;
		}
		if (opt != 'g') {
			continue;
		}
		if (optarg == NULL || optarg[0] == '\0') {
			ret = -1;
			continue;
		}
		if (!*found) {
			safe_strncpy(group_buf, optarg, group_buf_size);
			*found = 1;
		}
	}
	conf_getopt_reset();
	free(shortopts_buf);
	free(argv_copy);
	return ret;
}

int _config_group_begin(void *data, int argc, char *argv[])
{
	int opt = 0;

	const char *group_name = NULL;
	const char *inherit_group_name = NULL;
	if (argc < 2) {
		return -1;
	}

	/* clang-format off */
	static struct option long_options[] = {
		{"inherit", required_argument, NULL, 'h'},
		{NULL, no_argument, NULL, 0}
	};
	/* clang-format on */

	group_name = argv[1];
	if (group_name[0] == '\0') {
		group_name = NULL;
	}

	while (1) {
		opt = getopt_long_only(argc, argv, "n", long_options, NULL);
		if (opt == -1) {
			break;
		}

		switch (opt) {
		case 'h': {
			inherit_group_name = optarg;
			break;
		}
		default:
			break;
		}
	}

	if (_config_current_group_push(group_name, inherit_group_name) != 0) {
		return -1;
	}

	return 0;
}

int _config_group_end(void *data, int argc, char *argv[])
{
	_config_current_group_pop();
	return 0;
}

int _config_group_match(void *data, int argc, char *argv[])
{
	int opt = 0;
	int optind_last = 0;
	struct dns_conf_group_info *saved_group_info = _config_current_group();
	const char *group_name = saved_group_info->group_name;
	char group_name_buf[DNS_MAX_CONF_CNAME_LEN];

	/* clang-format off */
	static struct option long_options[] = {
		{"domain", required_argument, NULL, 'd'},
		{"client-ip", required_argument, NULL, 'c'},
		{"group", required_argument, NULL, 'g'},
		{NULL, no_argument, NULL, 0}
	};
	/* clang-format on */

	if (argc <= 1 || group_name == NULL) {
		tlog(TLOG_ERROR, "invalid parameter.");
		goto errout;
	}

	_config_set_current_group(_config_default_group());

	int group_found = 0;
	if (_config_prescan_group_option(argc, argv, "g:", long_options, group_name_buf, sizeof(group_name_buf),
									 &group_found) != 0) {
		tlog(TLOG_ERROR, "invalid group option.");
		goto errout;
	}
	if (group_found) {
		group_name = group_name_buf;
	}
	optind = 1;
	optind_last = 1;

	while (1) {
		opt = getopt_long_only(argc, argv, "g:", long_options, NULL);
		if (opt == -1) {
			break;
		}

		switch (opt) {
		case 'g': {
			group_name = optarg;
			break;
		}
		case 'd': {
			const char *domain = optarg;

			if (_conf_domain_rule_group(domain, group_name) != 0) {
				tlog(TLOG_ERROR, "set group match for domain %s failed.", optarg);
				goto errout;
			}
			break;
		}
		case 'c': {
			char *client_ip = optarg;
			if (_config_client_rule_group_add(client_ip, group_name) != 0) {
				tlog(TLOG_ERROR, "add group rule failed.");
				goto errout;
			}
			break;
		}
		default:
			if (optind > optind_last) {
				tlog(TLOG_WARN, "unknown group-match option: %s at '%s:%d'.", argv[optind - 1], conf_get_conf_file(),
					 conf_get_current_lineno());
			}
			break;
		}
		optind_last = optind;
	}

	_config_set_current_group(saved_group_info);

	return 0;
errout:
	_config_set_current_group(saved_group_info);
	return -1;
}