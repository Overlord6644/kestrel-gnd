// Unit test of radio/rtp_depay: single, aggregated and fragmented NALs, loss,
// late packets, a restarted sender, and damaged packets.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "radio/rtp_depay.hpp"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
using Bytes = std::vector<uint8_t>;

struct Got { Bytes d; uint32_t ts; bool last; uint64_t at; };

static Bytes rtp(uint16_t seq, uint32_t ts, bool m, const Bytes& body, uint32_t ssrc = 7) {
    Bytes p = {0x80, (uint8_t)(97 | (m ? 0x80 : 0)), (uint8_t)(seq >> 8), (uint8_t)seq,
               (uint8_t)(ts >> 24), (uint8_t)(ts >> 16), (uint8_t)(ts >> 8), (uint8_t)ts,
               (uint8_t)(ssrc >> 24), (uint8_t)(ssrc >> 16), (uint8_t)(ssrc >> 8), (uint8_t)ssrc};
    p.insert(p.end(), body.begin(), body.end());
    return p;
}
static Bytes fu(int type, bool s, bool e, const Bytes& part) {
    Bytes b = {49 << 1, 1, (uint8_t)((s ? 0x80 : 0) | (e ? 0x40 : 0) | type)};
    b.insert(b.end(), part.begin(), part.end());
    return b;
}

int main() {
    std::vector<Got> got;
    auto make = [&] {
        got.clear();
        return radio::RtpDepay([&](const radio::RtpDepay::Nal& n) {
            got.push_back({Bytes(n.data, n.data + n.len), n.ts, n.last, n.recv_us});
        });
    };
    auto in = [](radio::RtpDepay& d, const Bytes& p, uint64_t t = 1) { return d.packet(p.data(), p.size(), t); };

    { auto d = make();                                   // single, across the sequence wrap
      CHECK(in(d, rtp(65535, 10, false, {0x40, 1, 9})) && in(d, rtp(0, 10, true, {0x02, 1, 8, 7})));
      CHECK(got.size() == 2 && !got[0].last && got[1].last && d.lost() == 0);
      CHECK((got[1].d == Bytes{0x02, 1, 8, 7})); }
    { auto d = make();                                   // aggregated
      in(d, rtp(1, 10, true, {48 << 1, 1, 0, 3, 0x40, 1, 5, 0, 4, 0x42, 1, 6, 7}));
      CHECK(got.size() == 2 && !got[0].last && got[1].last && (got[1].d == Bytes{0x42, 1, 6, 7}));
      in(d, rtp(2, 20, true, {48 << 1, 1, 0, 200, 1, 2}));   // a size past the end
      CHECK(got.size() == 2); }
    { auto d = make();                                   // fragmented: header rebuilt, first arrival kept
      in(d, rtp(1, 10, false, fu(19, true, false, {1, 2})), 100);
      in(d, rtp(2, 10, false, fu(19, false, false, {3})), 200);
      in(d, rtp(3, 10, true, fu(19, false, true, {4})), 300);
      CHECK(got.size() == 1 && (got[0].d == Bytes{19 << 1, 1, 1, 2, 3, 4}) && got[0].last && got[0].at == 100); }
    { auto d = make();                                   // a fragment lost: the NAL goes, the next is whole
      in(d, rtp(1, 10, false, fu(1, true, false, {1})));
      in(d, rtp(3, 10, true, fu(1, false, true, {3})));
      in(d, rtp(4, 20, false, fu(1, true, false, {5})));
      in(d, rtp(5, 20, true, fu(1, false, true, {6})));
      CHECK(got.size() == 1 && (got[0].d == Bytes{2, 1, 5, 6}) && d.lost() == 1 && d.broken_nals() == 1); }
    { auto d = make();                                   // late and repeated packets
      in(d, rtp(10, 10, true, {2, 1, 1}));
      in(d, rtp(10, 10, true, {2, 1, 1}));
      in(d, rtp(9, 5, true, {2, 1, 1}));
      CHECK(got.size() == 1 && d.late() == 2 && d.lost() == 0); }
    { auto d = make();                                   // the sender starts again
      in(d, rtp(500, 10, true, {2, 1, 1}, 7));
      in(d, rtp(3, 99, true, {2, 1, 1}, 8));
      CHECK(got.size() == 2 && d.lost() == 0); }
    { auto d = make();                                   // not RTP, too short
      CHECK(!in(d, {1, 2, 3}) && !in(d, Bytes(20, 0)) && !in(d, rtp(1, 1, false, {}))); }
    { auto d = make();                                   // noise: nothing read past the end (run under ASan)
      srand(1);
      for (int i = 0; i < 300000; i++) {
          Bytes p(rand() % 80);
          for (auto& b : p) b = (uint8_t)rand();
          if (!p.empty()) p[0] = (uint8_t)(0x80 | (p[0] & 0x3f));
          if (p.size() > 12 && i % 2) p[12] = (uint8_t)((i % 4 == 1 ? 48 : 49) << 1);
          Bytes tight(p);
          in(d, tight);
      } }
    std::printf(fails ? "%d failed\n" : "ok\n", fails);
    return fails != 0;
}
