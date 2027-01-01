/* Some sites hide video by gluing a picture in front of each MPEG-TS piece. Copies only the video
   packets. Returns 1 when it cleaned the file, 0 when the file was not disguised, -1 on failure.
   Needs OPEN(path, mode) and the type of a path. */
static int unmask(const PATH_CHAR *from, const PATH_CHAR *to) {
    enum { PACKET = 188, SIZE = 4 << 20 };
    static const unsigned char png[] = { 0x89, 'P', 'N', 'G' };
    FILE *in = OPEN(from, "rb"), *out = NULL;
    unsigned char *b = malloc(SIZE);
    size_t have = in && b ? fread(b, 1, SIZE, in) : 0;
    int result = !in || !b ? -1 : 0;
    if (have > 4 && (!memcmp(b, png, 4) || !memcmp(b, "GIF8", 4) || !memcmp(b, "\xff\xd8\xff", 3)) && (out = OPEN(to, "wb"))) {
        size_t at = 0, packets = 0;
        int synced = 0, end = 0;
        while (result == 0) {
            if (have - at < 3 * PACKET && !end) {
                memmove(b, b + at, have - at);
                have -= at; at = 0;
                size_t got = fread(b + have, 1, SIZE - have, in);
                have += got;
                end = got == 0;
                continue;
            }
            if (have - at < PACKET) break;
            if (!synced) synced = have - at > 2 * PACKET && b[at] == 0x47 && b[at + PACKET] == 0x47 && b[at + 2 * PACKET] == 0x47;
            if (synced && b[at] == 0x47) {
                if (fwrite(b + at, 1, PACKET, out) != PACKET) result = -1;
                at += PACKET; packets++;
            } else { synced = 0; at++; }
        }
        if (ferror(in) || fclose(out)) result = -1;
        if (result == 0) result = packets > 0;
    }
    if (in) fclose(in);
    free(b);
    return result;
}
