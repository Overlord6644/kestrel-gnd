// wyvern/latency/air_times: what the timing relay sends, read and matched.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>

#include "wyvern/latency/air_times.hpp"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main() {
    // the relay: a socket on a free port
    const int relay = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(relay, (sockaddr*)&a, sizeof a);
    socklen_t al = sizeof a;
    getsockname(relay, (sockaddr*)&a, &al);
    timeval tv{1, 0};
    setsockopt(relay, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    auto& at = wyvern::AirTimes::instance();
    CHECK(at.open(ntohs(a.sin_port)));
    at.tick(1);
    uint8_t m[128];
    sockaddr_in k{};
    socklen_t kl = sizeof k;
    const ssize_t n = recvfrom(relay, m, sizeof m, 0, (sockaddr*)&k, &kl);
    CHECK(n == 8 && sc_type(m, (int)n) == SC_SUBSCRIBE && m[6] == SC_SUB_WANT_PRE);
    at.tick(2);                                       // not again so soon
    CHECK(recv(relay, m, sizeof m, MSG_DONTWAIT) < 0);

    auto frame = [&](uint8_t flags, uint32_t ts, uint64_t cap, uint64_t ready) {
        uint8_t f[52] = {};
        sc_head(f, SC_FRAME);
        f[7] = flags;
        sc_put32(f + 12, ts);
        sc_put64(f + 24, ready);
        sc_put64(f + 36, cap);
        sendto(relay, f, sizeof f, 0, (sockaddr*)&k, kl);
    };
    wyvern::AirTimes::Frame f;
    CHECK(!at.find(1000, f));
    frame(SC_FLAG_PRE, 1000, 5000000, 5009000);       // early: before its picture
    usleep(20000);
    at.readable();
    CHECK(at.find(1000, f) && f.cap_us == 5000000 && f.ready_us == 5009000 && f.early && !f.rx_us);
    sc_times t{0, 1000, 5021000, 300, 12};
    CHECK(sendto(relay, m, sc_times_write(m, &t), 0, (sockaddr*)&k, kl) == SC_TIMES_LEN);
    frame(0, 1000, 5000000, 5009000);                 // and the normal one after
    frame(0, 2000, 0, 0);                             // a picture the relay could not time
    usleep(20000);
    at.readable();
    CHECK(at.find(1000, f) && f.rx_us == 5021000 && f.sync_err_us == 300 && f.cap_us == 5000000);
    CHECK(!at.find(2000, f));
    CHECK(at.heard() == 2 && at.early() == 1);

    // reports: ours go to the relay, the PC's are kept
    sc_report r{SC_SRC_VRX, SC_C2A, SC_Q_GOOD, 24000, 30000, 300, 90, 1};
    at.report(r);
    const ssize_t rn = recv(relay, m, sizeof m, 0);
    sc_report back{};
    CHECK(rn == SC_REPORT_LEN && !sc_report_read(m, (int)rn, &back) && back.median_us == 24000);
    sc_report pc{SC_SRC_PC_UVC, SC_C2A, SC_Q_GOOD, 61000, 70000, 400, 60, 7};
    uint64_t when = 0;
    CHECK(!at.peer(back, when));
    sendto(relay, m, sc_report_write(m, &pc), 0, (sockaddr*)&k, kl);
    usleep(20000);
    at.readable();
    CHECK(at.peer(back, when) && back.source == SC_SRC_PC_UVC && back.median_us == 61000 && when);
    close(relay);
    printf(fails ? "air_times: %d failed\n" : "air_times: all passed\n", fails);
    return fails != 0;
}
