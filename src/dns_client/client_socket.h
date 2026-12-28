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

#ifndef _DNS_CLIENT_CLIENT_SOCKET_
#define _DNS_CLIENT_CLIENT_SOCKET_

#include "dns_client.h"

#ifdef __cplusplus
extern "C" {
#endif /*__cplusplus */

int _dns_client_send_data_to_buffer(struct dns_server_info *server_info, void *packet, int len);

int _dns_client_copy_data_to_buffer(struct dns_server_info *server_info, void *packet, int len);

int _dns_client_socket_send(struct dns_server_info *server_info);

int _dns_client_socket_recv(struct dns_server_info *server_info);

int _dns_client_create_socket(struct dns_server_info *server_info);

void _dns_client_close_socket(struct dns_server_info *server_info);

/*
 * Close the connection only while server_info->conn_gen still equals
 * expected_gen. Returns non-zero when this call actually tore down the
 * still-held connection resources (conn_gen is incremented once under
 * server_info->lock); returns 0 when the close was deferred by the process
 * guard, the generation no longer matches, or the connection was already
 * closed (duplicate close).
 */
int _dns_client_close_socket_if_gen(struct dns_server_info *server_info, uint64_t expected_gen);

void _dns_client_close_socket_ext(struct dns_server_info *server_info, int no_del_conn_list);

/* Same return semantics as _dns_client_close_socket_if_gen(). */
int _dns_client_close_socket_ext_if_gen(struct dns_server_info *server_info, int no_del_conn_list, uint64_t expected_gen);

void _dns_client_shutdown_socket(struct dns_server_info *server_info);

/*
 * Re-entrancy guard around the HTTP/2 and QUIC poll-and-dispatch loops.
 * Call _dns_client_process_guard_enter() before iterating conn_stream_list /
 * polling the connection, and _dns_client_process_guard_leave() when done.
 * While the guard is held, _dns_client_close_socket()/_ext() defer the
 * actual teardown instead of freeing state the loop is still using; the
 * deferred close is executed by _dns_client_process_guard_leave() once the
 * outermost guard exits.
 */
void _dns_client_process_guard_enter(struct dns_server_info *server_info);

void _dns_client_process_guard_leave(struct dns_server_info *server_info);

#ifdef __cplusplus
}
#endif /*__cplusplus */
#endif
