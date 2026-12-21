// The AR8030's client library, for a build without it: no chip is ever found.
// Built in when libar8030_client.so is missing (CMakeLists.txt), so that a box
// whose radio belongs to the system (bsp/sphere_link.cpp) links without it.
extern "C" {
#include "radio/bb_client.h"

int bb_dev_getlist(bb_host_t*, bb_dev_list_t** list) { if (list) *list = nullptr; return 0; }
int bb_dev_freelist(bb_dev_list_t*) { return 0; }
bb_dev_handle_t* bb_dev_open(bb_dev_t*) { return nullptr; }
int bb_dev_close(bb_dev_handle_t*) { return -1; }
int bb_host_connect(bb_host_t**, const char*, int) { return -1; }
int bb_host_disconnect(bb_host_t*) { return -1; }
int bb_ioctl_ex(bb_dev_handle_t*, uint32_t, const void*, void*, int) { return -1; }
int bb_socket_open(bb_dev_handle_t*, bb_slot_e, uint32_t, uint32_t, bb_sock_opt_t*) { return -1; }
int bb_socket_read(int, void*, uint32_t, int) { return -1; }
int bb_socket_write(int, const void*, uint32_t, int) { return -1; }
int bb_socket_close(int) { return -1; }

// ar_libre's own calls, which the analog receiver's engine makes
// (third_party/analogascention/arlink.h): refused, so ANALOG never starts.
int arlink_request(uint32_t, const void*, uint32_t, void*, uint32_t, uint32_t* got, int) { if (got) *got = 0; return -1; }
int arlink_post(uint32_t, const void*, uint32_t) { return -1; }
void arlink_set_heartbeat(int) {}
int arlink_devfd(void) { return -1; }
}
