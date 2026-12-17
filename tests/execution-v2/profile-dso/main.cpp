extern "C" int profile_portable();
extern "C" int profile_compat();
int main() { return profile_portable() + profile_compat() == 2 ? 0 : 1; }
