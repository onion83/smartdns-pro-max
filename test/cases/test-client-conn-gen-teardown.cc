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

/*
 * Targeted regression tests for the conn_gen teardown fix.
 *
 * conn_gen is the connection lifecycle generation protected by
 * server_info->lock. It is incremented once on successful connect
 * (_dns_client_create_socket) AND once when the still-held connection
 * resources are actually torn down (_dns_client_close_socket_ext_gen).
 * Deferred-close registration, generation mismatch and duplicate close do
 * NOT increment it. The two _dns_client_close_socket*_if_gen() helpers return
 * non-zero only when the calling invocation actually tore the connection down.
 *
 * Covered scenarios:
 *   - _if_gen return semantics: actual teardown / mismatch / duplicate / deferred.
 *   - Nested process guard: a deferred close bumps conn_gen exactly once, at the
 *     outermost guard exit (not at registration, not at an inner exit).
 *   - TCP EOF and QUIC peer-close each reconnect exactly once and keep the
 *     pending send queue / conn_stream_list.
 *   - A query callback that closes the connection stops processing of remaining
 *     TCP frames and does not clear the send queue; a callback that reconnects
 *     leaves the NEW send queue intact for the stale processing path.
 *
 * The synthetic server_info objects are deliberately NOT linked into
 * client.dns_server_list and their fds are either unregistered or kept
 * non-ready, so the real client worker thread never processes them; each test
 * drives the process function directly on the test thread.
 */

#include "include/utils.h"
#include "gtest/gtest.h"

#include "dns_client/client_quic.h"
#include "dns_client/client_socket.h"
#include "dns_client/client_tcp.h"
#include "dns_client/conn_stream.h"
#include "dns_client/dns_client.h"
#include "dns_client/query.h"
#include "dns_client/server_info.h"
#include "smartdns/dns_client.h"

#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

/* Injection hooks defined by neighbouring test translation units. */
extern thread_local int (*override_socket)(int, int, int);
extern thread_local int (*override_connect)(int, const struct sockaddr *, socklen_t);

class ClientConnGenTeardown : public ::testing::Test
{
  protected:
	void SetUp() override
	{
		ASSERT_EQ(dns_client_init(), 0);
	}

	void TearDown() override
	{
		dns_client_exit();
	}
};

/*
 * Build a synthetic server_info. The lock MUST be recursive: the reconnect
 * paths call _dns_client_create_socket() while already holding server_info->lock,
 * exactly as production does (server_info.c initialises it recursive).
 */
static struct dns_server_info *make_server_info(dns_server_type_t type, bool with_tls_ssl)
{
	struct dns_server_info *server_info = (struct dns_server_info *)calloc(1, sizeof(*server_info));
	INIT_LIST_HEAD(&server_info->list);
	INIT_LIST_HEAD(&server_info->check_list);
	INIT_LIST_HEAD(&server_info->conn_stream_list);
	INIT_LIST_HEAD(&server_info->http2_pending_stream_list);

	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&server_info->lock, &attr);
	pthread_mutexattr_destroy(&attr);

	atomic_set(&server_info->refcnt, 1);
	atomic_set(&server_info->is_alive, 1);
	atomic_set(&server_info->retired, 0);
	server_info->type = type;
	server_info->fd = -1;
	/* CONNECTING (not CONNECTED) avoids a real blocking SSL_shutdown() on the
	 * synthetic, non-network-backed SSL object during teardown. */
	server_info->status = DNS_SERVER_STATUS_CONNECTING;
	server_info->ai_family = AF_INET;
	server_info->ai_addrlen = sizeof(struct sockaddr_in);
	snprintf(server_info->ip, sizeof(server_info->ip), "127.0.0.1");
	server_info->port = 853;

	if (with_tls_ssl) {
		SSL_CTX *ssl_ctx = SSL_CTX_new(TLS_client_method());
		server_info->ssl = SSL_new(ssl_ctx);
		SSL_CTX_free(ssl_ctx); /* SSL keeps its own reference */
	}

	return server_info;
}

static uint64_t server_gen(struct dns_server_info *server_info)
{
	pthread_mutex_lock(&server_info->lock);
	uint64_t gen = server_info->conn_gen;
	pthread_mutex_unlock(&server_info->lock);
	return gen;
}

/* ---- reconnect helpers: keep every created fd non-ready so the worker sleeps ---- */

static thread_local std::vector<int> quiet_write_ends;

static int quiet_socket(int, int, int)
{
	int fds[2];
	if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
		return -1;
	}
	/* Read end is returned as the "socket"; an empty pipe read end is neither
	 * readable nor writable, so registering it in epoll never wakes the worker. */
	quiet_write_ends.push_back(fds[1]);
	return fds[0];
}

static int fake_connect(int, const struct sockaddr *, socklen_t)
{
	return 0;
}

static void close_quiet_write_ends()
{
	for (int fd : quiet_write_ends) {
		close(fd);
	}
	quiet_write_ends.clear();
}

/* ---- minimal DNS response construction for the callback-driven TCP tests ---- */

static std::vector<uint8_t> dns_a_response(uint16_t sid)
{
	std::vector<uint8_t> p;
	auto u16 = [&](uint16_t v) {
		p.push_back((uint8_t)(v >> 8));
		p.push_back((uint8_t)(v & 0xFF));
	};
	/* header: id, flags QR|RD|RA rcode0, qd=1 an=1 ns=0 ar=0 */
	u16(sid);
	u16(0x8180);
	u16(1);
	u16(1);
	u16(0);
	u16(0);
	/* question: a.test A IN */
	p.push_back(1);
	p.push_back('a');
	p.push_back(4);
	p.push_back('t');
	p.push_back('e');
	p.push_back('s');
	p.push_back('t');
	p.push_back(0);
	u16(1);
	u16(1);
	/* answer: name ptr to offset 12, A IN, ttl 300, rdlen 4, 192.0.2.1 */
	u16(0xC00C);
	u16(1);
	u16(1);
	p.push_back(0);
	p.push_back(0);
	p.push_back(1);
	p.push_back(0x2C);
	u16(4);
	p.push_back(192);
	p.push_back(0);
	p.push_back(2);
	p.push_back(1);
	return p;
}

static std::vector<uint8_t> tcp_frame(const std::vector<uint8_t> &payload)
{
	std::vector<uint8_t> f;
	f.push_back((uint8_t)((payload.size() >> 8) & 0xFF));
	f.push_back((uint8_t)(payload.size() & 0xFF));
	f.insert(f.end(), payload.begin(), payload.end());
	return f;
}

struct callback_ctx {
	int result_calls = 0;
	int action = DNS_CLIENT_ACTION_OK;
	bool do_reconnect = false;
	int new_queue_len = 0;
};

static int test_query_callback(const char *, dns_result_type rtype, struct dns_server_info *server_info,
							   struct dns_packet *, unsigned char *, int, void *user_ptr)
{
	auto *ctx = static_cast<callback_ctx *>(user_ptr);
	if (rtype != DNS_QUERY_RESULT) {
		return 0; /* DNS_QUERY_END: nothing to do */
	}
	ctx->result_calls++;
	if (ctx->do_reconnect) {
		/* Model a callback that closes AND reconnects, then enqueues fresh data. */
		_dns_client_close_socket(server_info);
		_dns_client_create_socket(server_info);
		memset(server_info->send_buff.data, 0xAB, ctx->new_queue_len);
		server_info->send_buff.len = ctx->new_queue_len;
	}
	return ctx->action;
}

static struct dns_query_struct *make_query(const char *domain, dns_client_callback cb, void *user_ptr)
{
	struct dns_query_struct *query = (struct dns_query_struct *)calloc(1, sizeof(*query));
	INIT_LIST_HEAD(&query->dns_request_list);
	INIT_LIST_HEAD(&query->conn_stream_list);
	INIT_LIST_HEAD(&query->period_list);
	pthread_mutex_init(&query->lock, NULL);
	atomic_set(&query->refcnt, 0);
	atomic_set(&query->dns_request_sent, 1);
	atomic_set(&query->retry_count, 1);
	snprintf(query->domain, sizeof(query->domain), "%s", domain);
	query->qtype = 1; /* A */
	query->callback = cb;
	query->user_ptr = user_ptr;
	_dns_client_query_get(query); /* hashmap-owned reference */
	_dns_client_add_hashmap(query); /* NOTE: randomises query->sid */
	return query;
}

/*
 * Actual teardown returns non-zero and bumps conn_gen exactly once; a repeated
 * close (generation now mismatched, and no resources left) returns 0 and does
 * not bump again.
 */
TEST_F(ClientConnGenTeardown, CloseIfGenActualTeardownBumpsOnceDuplicateDoesNot)
{
	struct dns_server_info *server_info = make_server_info(DNS_SERVER_TLS, true);
	ASSERT_NE(server_info->ssl, nullptr);
	pthread_mutex_lock(&server_info->lock);
	server_info->conn_gen = 7;
	pthread_mutex_unlock(&server_info->lock);

	EXPECT_NE(_dns_client_close_socket_if_gen(server_info, 7), 0);
	EXPECT_EQ(server_gen(server_info), 8u);
	EXPECT_EQ(server_info->ssl, nullptr);
	EXPECT_EQ(server_info->fd, -1);

	/* Same expected generation no longer matches: no teardown, no bump. */
	EXPECT_EQ(_dns_client_close_socket_if_gen(server_info, 7), 0);
	EXPECT_EQ(server_gen(server_info), 8u);

	/* Unconditional close on an already-disconnected server: still no bump. */
	_dns_client_close_socket(server_info);
	EXPECT_EQ(server_gen(server_info), 8u);

	free(server_info);
}

TEST_F(ClientConnGenTeardown, CloseIfGenMismatchReturnsZeroAndKeepsConnection)
{
	struct dns_server_info *server_info = make_server_info(DNS_SERVER_TLS, true);
	pthread_mutex_lock(&server_info->lock);
	server_info->conn_gen = 7;
	pthread_mutex_unlock(&server_info->lock);

	EXPECT_EQ(_dns_client_close_socket_if_gen(server_info, 99), 0);
	EXPECT_EQ(server_gen(server_info), 7u);
	EXPECT_NE(server_info->ssl, nullptr);

	_dns_client_close_socket(server_info);
	free(server_info);
}

/*
 * Nested guard: a close requested while the guard is held is deferred. It must
 * not bump conn_gen at registration nor at an inner guard exit; only the
 * outermost exit executes it and bumps exactly once.
 */
TEST_F(ClientConnGenTeardown, NestedGuardDeferredCloseBumpsOnceAtOutermostLeave)
{
	struct dns_server_info *server_info = make_server_info(DNS_SERVER_TLS, true);
	pthread_mutex_lock(&server_info->lock);
	server_info->conn_gen = 7;
	pthread_mutex_unlock(&server_info->lock);

	_dns_client_process_guard_enter(server_info);
	_dns_client_process_guard_enter(server_info);

	/* Deferred registration: returns 0, no bump, connection intact. */
	EXPECT_EQ(_dns_client_close_socket_if_gen(server_info, 7), 0);
	EXPECT_EQ(server_gen(server_info), 7u);
	EXPECT_NE(server_info->ssl, nullptr);
	EXPECT_EQ(server_info->close_deferred, 1);
	EXPECT_EQ(server_info->close_deferred_gen, 7u);

	/* Inner exit: still deferred, still no bump. */
	_dns_client_process_guard_leave(server_info);
	EXPECT_EQ(server_gen(server_info), 7u);
	EXPECT_EQ(server_info->close_deferred, 1);
	EXPECT_NE(server_info->ssl, nullptr);

	/* Outermost exit: executes the deferred close at the recorded generation. */
	_dns_client_process_guard_leave(server_info);
	EXPECT_EQ(server_gen(server_info), 8u);
	EXPECT_EQ(server_info->close_deferred, 0);
	EXPECT_EQ(server_info->ssl, nullptr);
	EXPECT_EQ(server_info->fd, -1);

	free(server_info);
}

/*
 * TCP EOF: recv returns 0, the connection is torn down (gen +1) and, because
 * send_buff still has pending data, reconnected exactly once (gen +1 more).
 * The pending send queue is preserved; recv_buff is cleared.
 */
TEST_F(ClientConnGenTeardown, TcpEofReconnectsOnceAndKeepsSendQueue)
{
	override_socket = quiet_socket;
	override_connect = fake_connect;
	Defer
	{
		override_socket = nullptr;
		override_connect = nullptr;
		close_quiet_write_ends();
	};

	struct dns_server_info *server_info = make_server_info(DNS_SERVER_TCP, false);
	int fds[2];
	ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, fds), 0);
	close(fds[1]); /* peer closed -> recv on fds[0] returns 0 (EOF) */
	server_info->fd = fds[0]; /* deliberately not registered in epoll */
	server_info->status = DNS_SERVER_STATUS_CONNECTED;
	memset(server_info->send_buff.data, 0xCD, 10);
	server_info->send_buff.len = 10;
	pthread_mutex_lock(&server_info->lock);
	server_info->conn_gen = 7;
	pthread_mutex_unlock(&server_info->lock);

	struct epoll_event event = {};
	event.events = EPOLLIN;
	event.data.ptr = server_info;
	EXPECT_EQ(_dns_client_process_tcp(server_info, &event, 0), 0);

	/* teardown (+1) then exactly one reconnect (+1). */
	EXPECT_EQ(server_gen(server_info), 9u);
	EXPECT_GT(server_info->fd, 0);
	EXPECT_EQ(server_info->recv_buff.len, 0);
	EXPECT_EQ(server_info->send_buff.len, 10);
	EXPECT_EQ((unsigned char)server_info->send_buff.data[0], 0xCD);

	_dns_client_close_socket(server_info);
	free(server_info);
}

/*
 * QUIC peer close: SSL_get_shutdown != 0 triggers close with no_del_conn_list=1
 * (gen +1) and exactly one reconnect (gen +1). The conn_stream_list is kept so
 * pending streams can be resent on the new connection.
 */
TEST_F(ClientConnGenTeardown, QuicPeerCloseReconnectsOnceAndKeepsStreams)
{
#if defined(OSSL_QUIC1_VERSION) && !defined(OPENSSL_NO_QUIC)
	override_socket = quiet_socket;
	override_connect = fake_connect;
	Defer
	{
		override_socket = nullptr;
		override_connect = nullptr;
		close_quiet_write_ends();
	};

	struct dns_server_info *server_info = make_server_info(DNS_SERVER_QUIC, false);
	SSL_CTX *quic_ctx = SSL_CTX_new(OSSL_QUIC_client_method());
	ASSERT_NE(quic_ctx, nullptr);
	server_info->ssl_ctx = quic_ctx; /* kept alive: create_socket_quic needs it */
	/*
	 * OpenSSL ignores SSL_set_shutdown() on an unconnected OSSL_QUIC SSL object,
	 * so use a TLS SSL object solely to synthesize SSL_get_shutdown() != 0; the
	 * reconnect path still creates a real QUIC SSL from server_info->ssl_ctx.
	 */
	SSL_CTX *shut_ctx = SSL_CTX_new(TLS_client_method());
	ASSERT_NE(shut_ctx, nullptr);
	server_info->ssl = SSL_new(shut_ctx);
	SSL_CTX_free(shut_ctx);
	ASSERT_NE(server_info->ssl, nullptr);
	SSL_set_shutdown(server_info->ssl, SSL_RECEIVED_SHUTDOWN);

	int fds[2];
	ASSERT_EQ(socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, fds), 0);
	quiet_write_ends.push_back(fds[1]);
	server_info->fd = fds[0]; /* not registered in epoll */
	ASSERT_EQ(SSL_get_shutdown(server_info->ssl) != 0, true);

	/* One pending stream so the reconnect branch is taken. */
	struct dns_conn_stream *conn_stream = _dns_client_conn_stream_new();
	ASSERT_NE(conn_stream, nullptr);
	conn_stream->server_info = server_info;
	conn_stream->type = DNS_SERVER_QUIC;
	pthread_mutex_lock(&server_info->lock);
	list_add_tail(&conn_stream->server_list, &server_info->conn_stream_list);
	server_info->conn_gen = 7;
	pthread_mutex_unlock(&server_info->lock);

	struct epoll_event event = {};
	event.events = EPOLLIN;
	event.data.ptr = server_info;
	EXPECT_EQ(_dns_client_process_quic(server_info, &event, 0), 0);

	EXPECT_EQ(server_gen(server_info), 9u);
	EXPECT_GT(server_info->fd, 0);
	EXPECT_FALSE(list_empty(&server_info->conn_stream_list));

	/* cleanup: detach the preserved stream, then tear the reconnected socket down */
	pthread_mutex_lock(&server_info->lock);
	list_del_init(&conn_stream->server_list);
	conn_stream->server_info = NULL;
	pthread_mutex_unlock(&server_info->lock);
	_dns_client_conn_stream_put(conn_stream);
	_dns_client_close_socket(server_info);
	SSL_CTX_free(quic_ctx);
	free(server_info);
#else
	GTEST_SKIP() << "OpenSSL QUIC support is not enabled";
#endif
}

/*
 * A query callback that closes the connection (RETRY) while two TCP frames are
 * buffered: processing stops after the first frame, the second frame is NOT
 * dispatched, and the pending send queue is not cleared by a stale errout.
 */
TEST_F(ClientConnGenTeardown, CallbackCloseStopsRemainingFramesAndKeepsSendQueue)
{
	struct dns_server_info *server_info = make_server_info(DNS_SERVER_TCP, false);
	callback_ctx ctx;
	ctx.action = DNS_CLIENT_ACTION_RETRY;
	struct dns_query_struct *query = make_query("a.test", test_query_callback, &ctx);

	int sp[2];
	ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sp), 0);
	std::vector<uint8_t> frame = tcp_frame(dns_a_response(query->sid));
	std::vector<uint8_t> two;
	two.insert(two.end(), frame.begin(), frame.end());
	two.insert(two.end(), frame.begin(), frame.end());
	ASSERT_EQ(write(sp[1], two.data(), two.size()), (ssize_t)two.size());
	server_info->fd = sp[0]; /* not registered in epoll */
	server_info->status = DNS_SERVER_STATUS_CONNECTED;
	memset(server_info->send_buff.data, 0xCD, 10);
	server_info->send_buff.len = 10;
	pthread_mutex_lock(&server_info->lock);
	server_info->conn_gen = 5;
	pthread_mutex_unlock(&server_info->lock);

	struct epoll_event event = {};
	event.events = EPOLLIN;
	event.data.ptr = server_info;
	EXPECT_EQ(_dns_client_process_tcp(server_info, &event, 0), 0);

	EXPECT_EQ(ctx.result_calls, 1); /* second frame never dispatched */
	EXPECT_EQ(server_gen(server_info), 6u); /* teardown only, no reconnect */
	EXPECT_EQ(server_info->fd, -1);
	EXPECT_EQ(server_info->send_buff.len, 10);
	EXPECT_EQ((unsigned char)server_info->send_buff.data[0], 0xCD);

	close(sp[1]);
	_dns_client_close_socket(server_info);
	free(server_info);
}


/*
 * A query callback that closes AND reconnects: the stale processing path stops
 * and the NEW send queue enqueued after the reconnect is preserved.
 */
TEST_F(ClientConnGenTeardown, CallbackReconnectKeepsNewSendQueue)
{
	override_socket = quiet_socket;
	override_connect = fake_connect;
	Defer
	{
		override_socket = nullptr;
		override_connect = nullptr;
		close_quiet_write_ends();
	};

	struct dns_server_info *server_info = make_server_info(DNS_SERVER_TCP, false);
	callback_ctx ctx;
	ctx.action = DNS_CLIENT_ACTION_OK;
	ctx.do_reconnect = true;
	ctx.new_queue_len = 20;
	struct dns_query_struct *query = make_query("a.test", test_query_callback, &ctx);

	int sp[2];
	ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sp), 0);
	std::vector<uint8_t> frame = tcp_frame(dns_a_response(query->sid));
	std::vector<uint8_t> two;
	two.insert(two.end(), frame.begin(), frame.end());
	two.insert(two.end(), frame.begin(), frame.end());
	ASSERT_EQ(write(sp[1], two.data(), two.size()), (ssize_t)two.size());
	server_info->fd = sp[0]; /* not registered in epoll */
	server_info->status = DNS_SERVER_STATUS_CONNECTED;
	pthread_mutex_lock(&server_info->lock);
	server_info->conn_gen = 5;
	pthread_mutex_unlock(&server_info->lock);

	struct epoll_event event = {};
	event.events = EPOLLIN;
	event.data.ptr = server_info;
	EXPECT_EQ(_dns_client_process_tcp(server_info, &event, 0), 0);

	EXPECT_EQ(ctx.result_calls, 1);
	EXPECT_EQ(server_gen(server_info), 7u); /* teardown (+1) + reconnect (+1) */
	EXPECT_GT(server_info->fd, 0);
	EXPECT_EQ(server_info->send_buff.len, 20);
	EXPECT_EQ((unsigned char)server_info->send_buff.data[0], 0xAB);

	close(sp[1]);
	_dns_client_close_socket(server_info);
	free(server_info);
}
