// clang-format off
#include "gtest/gtest.h"
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include "include/utils.h"
#include "smartdns/domain_match.h"
#include "smartdns/dns_conf.h"
// clang-format on

namespace
{
std::string Blob(unsigned field, const std::string &value)
{
	return std::string(1, char(field * 8 + 2)) + std::string(1, char(value.size())) + value;
}
std::string Data(const std::string &domain)
{
	return Blob(1, Blob(1, "google") + Blob(2, std::string("\x08\x02", 2) + Blob(2, domain)));
}
int SnapshotChecks()
{
	smartdns::TempFile first, next, conf;
	if (!first.Write(Data("example.com")) || !next.Write(Data("next.test")) ||
		!conf.Write("server 127.0.0.1:61053\ngeosite-db " + first.GetPath() +
					" 0\ndomain-rules /geosite-db:google/ -a #\n"))
		return 8;
	if (dns_server_load_conf(conf.GetPath().c_str()))
		return 1;
	unsigned char key[5];
	char marker[64];
	if (dns_match_register("geosite-db:google", marker, sizeof(marker)) || dns_match_key(marker, key, 5) != 5)
		return 2;
	unsigned id = dns_match_key_id(key, 5);
	auto initial = dns_match_acquire();
	if (!dns_match_cache_allowed(initial) || dns_match_test(id, ".", initial) != 0)
		return 10;
	auto retained = dns_match_retain(initial);
	dns_match_release(initial);
	if (dns_match_test(id, "example.com", retained) != 1)
		return 11;
	dns_match_release(retained);
	std::vector<dns_match_runtime *> pins;
	pins.push_back(dns_match_acquire());
	for (unsigned i = 0; i < 3; i++) {
		auto candidate = dns_match_prepare(next.GetPath().c_str());
		if (!candidate)
			return 3;
		dns_match_publish(candidate);
		if (dns_match_cache_allowed(pins[0]))
			return 9;
		pins.push_back(dns_match_acquire());
	}
	auto unexpected = dns_match_prepare(first.GetPath().c_str());
	if (unexpected)
		return 4;
	if (dns_match_test(id, "example.com", pins[0]) != 1 || dns_match_test(id, "next.test", pins[0]) != 0)
		return 5;
	dns_match_release(pins[0]);
	auto candidate = dns_match_prepare(first.GetPath().c_str());
	if (!candidate)
		return 6;
	dns_match_publish(candidate);
	for (unsigned i = 1; i < pins.size(); i++)
		dns_match_release(pins[i]);
	std::atomic<bool> stop{false}, good{true};
	std::vector<std::thread> readers;
	for (int i = 0; i < 4; i++)
		readers.emplace_back([&] {
			while (!stop.load()) {
				auto r = dns_match_acquire();
				int a = dns_match_test(id, "example.com", r);
				int b = dns_match_test(id, "next.test", r);
				if (a < 0 || b < 0 || a + b != 1)
					good = false;
				dns_match_release(r);
			}
		});
	unsigned published = 0;
	for (unsigned i = 0; i < 100 && published < 30; i++) {
		auto r = dns_match_prepare((i % 2 ? first : next).GetPath().c_str());
		if (r) {
			dns_match_publish(r);
			published++;
		}
		std::this_thread::yield();
	}
	stop = true;
	for (auto &reader : readers)
		reader.join();
	dns_server_load_exit();
	return good && published >= 20 ? 0 : 7;
}
} // namespace
TEST(DomainMatch, SnapshotLifetimeGenerationLimitAndConcurrentPublication)
{
	ASSERT_EXIT(_exit(SnapshotChecks()), ::testing::ExitedWithCode(0), "");
}

TEST(DomainMatch, LegacyPolicyGenerationBlocksStaleCacheWrites)
{
	uint64_t gen_before = 0;
	struct dns_match_runtime *rt_before = dns_match_acquire_gen(&gen_before);
	ASSERT_TRUE(dns_match_cache_allowed_gen(rt_before, gen_before));

	/* Simulate legacy geosite content-change flush lifecycle. */
	dns_match_policy_begin_flush();
	EXPECT_FALSE(dns_match_cache_allowed_gen(rt_before, gen_before));
	int stale_locked = dns_match_cache_begin_gen(rt_before, gen_before);
	if (stale_locked) {
		dns_match_cache_end();
	}
	EXPECT_FALSE(stale_locked);

	uint64_t gen_during = 0;
	struct dns_match_runtime *rt_during = dns_match_acquire_gen(&gen_during);
	EXPECT_NE(gen_during, gen_before);
	EXPECT_FALSE(dns_match_cache_allowed_gen(rt_during, gen_during));

	dns_match_policy_end_flush();
	EXPECT_FALSE(dns_match_cache_allowed_gen(rt_before, gen_before));
	ASSERT_TRUE(dns_match_cache_begin_gen(rt_during, gen_during));
	dns_match_cache_end();

	dns_match_release(rt_during);
	dns_match_release(rt_before);
}
