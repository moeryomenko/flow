// No mock or interception. A successful setup alone is insufficient.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <liburing.h>

namespace {
void require(bool ok, const char *op, int rc) {
  if (!ok) {
    std::fprintf(stderr, "%s rc=%d (%s)\n", op, rc,
                 rc < 0 ? std::strerror(-rc) : "unexpected result");
    std::exit(1);
  }
}
} // namespace

int main() {
  io_uring ring{};

  io_uring_params p{};
  p.flags = IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN |
            IORING_SETUP_R_DISABLED;
  const int setup = io_uring_queue_init_params(8, &ring, &p);
  require(setup == 0, "io_uring_queue_init_params", setup);

  const int enabled = io_uring_enable_rings(&ring);
  require(enabled == 0, "io_uring_enable_rings", enabled);

  auto *sqe = io_uring_get_sqe(&ring);
  require(sqe != nullptr, "get_sqe", 0);

  constexpr unsigned long long cookie = 0x464c4f570001ULL;

  io_uring_prep_nop(sqe);
  io_uring_sqe_set_data64(sqe, cookie);

  const int posted = io_uring_submit_and_wait(&ring, 1);
  require(posted == 1, "submit_and_wait", posted);

  io_uring_cqe *entry{};
  const int rc = io_uring_peek_cqe(&ring, &entry);
  require(rc == 0 && entry, "peek_cqe", rc);
  require(entry->user_data == cookie && entry->res == 0 && entry->flags == 0,
          "NOP completion", entry->res);
  io_uring_cqe_seen(&ring, entry);
  require(io_uring_cq_ready(&ring) == 0, "extra completion", 0);
  io_uring_queue_exit(&ring);

  std::printf("kernel-nop-ok liburing=%d.%d flags=%x features=%x\n",
              io_uring_major_version(), io_uring_minor_version(), p.flags,
              p.features);
}
