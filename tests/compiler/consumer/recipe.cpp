[[clang::annotate("flow:flow;example")]] void example_descriptor();

[[clang::annotate("flow:blocking")]] void wait_for_io() noexcept;
[[clang::annotate("flow:blocking")]]
unsigned char const *blocking_buffer() noexcept;
unsigned char const *unknown_buffer() noexcept;
void unknown() noexcept;

[[clang::annotate("flow:task;produce;cpu;1;1;useful;1")]]
void produce([[clang::annotate(
    "flow:write;0;0;8;borrow")]] unsigned char *data) noexcept {
  data[0] = 37;
}

[[clang::annotate("flow:task;consume;cpu;1;1;useful;1")]] [[clang::annotate(
    "flow:after;produce;require_success")]]
unsigned char consume([[clang::annotate(
    "flow:read;0;0;8;borrow")]] unsigned char const *data) noexcept {
  return data[0];
}

[[clang::annotate(
    "flow:kernel;affine;affine_f32;avx2;split;temporal;0;0;false")]]
void affine_descriptor();
