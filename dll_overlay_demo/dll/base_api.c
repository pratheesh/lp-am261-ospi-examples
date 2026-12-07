/* Stand-in for the base image at DLL LINK time only (-Wl,--dynamic=exe): exports the API the DLLs import so the DLL link resolves them. The real definitions are in main.c;
 * the base-image export table of the target maps these names to the real addresses at load time. */
int base_scale = 3;
int base_clip(int x) { return x < 0 ? 0 : (x > 255 ? 255 : x); }
unsigned base_log[4];
void base_note(unsigned v) { static unsigned i; base_log[i++ & 3u] = v; }
