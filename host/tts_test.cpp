// PC で音声合成: tts_test out.wav "かな" → 24 kHz モノラル WAV
#include "KoyoriVoice.h"
#include <cstdio>
#include <vector>
static std::vector<int16_t> pcm;
static bool sink(const int16_t *p, int n) { pcm.insert(pcm.end(), p, p + n); return true; }
int main(int argc, char **argv) {
    static koyori::Voice voice;
    if (argc < 3) return 2;
    if (!voice.say(argv[2], sink)) { std::printf("error: %s\n", voice.error().c_str()); return 1; }
    std::printf("phones=%d accent=%s sec=%.2f\n", voice.phoneCount(), voice.accent().c_str(), pcm.size() / 24000.0);
    uint32_t bytes = pcm.size() * 2, v[] = {36 + bytes, 16, 24000, 48000};
    uint16_t f[] = {1, 1}, g[] = {2, 16};
    FILE *o = std::fopen(argv[1], "wb");
    std::fwrite("RIFF", 1, 4, o); std::fwrite(&v[0], 4, 1, o); std::fwrite("WAVEfmt ", 1, 8, o); std::fwrite(&v[1], 4, 1, o);
    std::fwrite(f, 2, 2, o); std::fwrite(&v[2], 4, 2, o); std::fwrite(g, 2, 2, o); std::fwrite("data", 1, 4, o);
    std::fwrite(&bytes, 4, 1, o); std::fwrite(pcm.data(), 2, pcm.size(), o); std::fclose(o);
}
