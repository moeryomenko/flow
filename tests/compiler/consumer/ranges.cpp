[[clang::annotate("flow:flow;range_transfer")]]
void range_transfer_descriptor();

[[clang::annotate("flow:task;write_range;cpu;1;1;useful;1")]]
void write_range(
    [[clang::annotate(
        "flow:write;0;offset;length;transfer")]] unsigned char *data,
    unsigned offset, unsigned length) noexcept {
  data[2] = 81;
}
