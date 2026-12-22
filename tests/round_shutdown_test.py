"""Run the recorder save and radio decisions on the host with an in-memory WAV."""
from pathlib import Path
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[1] / "firmware/MimoPocket/Recorder.cpp").read_text()


def section(start, end):
    return src[src.index(start):src.index(end, src.index(start))]


program = r"""
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#define MIMO_POCKET_ROUND
#define FILE_READ 0
constexpr uint32_t headerSize=44, sampleRate=16000, bytesPerSecond=32000;
constexpr uint32_t maxAudioBytes=0xffffff00, wifiRetryMs=3000;
using String=std::string;
String fault, accessPassword="test";
struct Path: String {
    using String::String;
    struct Id: String {
        void toCharArray(char *out,size_t n) { assert(size()<n); strcpy(out,c_str()); }
    };
    Id substring(size_t a,size_t b) { Id id; id.append(substr(a,b-a)); return id; }
};
Path pendingPath="/recordings/1234567890-abcdef12.part";
const char *folder="/recordings";
char savedClipId[20];
bool displaySleeping,tagFinished,touch=true;
uint32_t savedAt,tagShownAt;
uint32_t millis(){return 123;}

bool deviceTouchAvailable(){return touch;}
struct Tags { unsigned count; } deviceTags,offeredTags;
uint32_t audioBytes=128, peak=1, libraryRevision=0, syncStartedAt=0;
bool useSd, roundOffRequested, wifiReady, truncated, corrupt, renameOK, writeOK;
struct { void end() {} } i2s;
uint8_t header[headerSize];
struct File {
    bool open=true, flushed=false;
    operator bool() const { return open; }
    void flush() { flushed=true; }
    void close() { open=false; }
    bool seek(int) { return writeOK; }
    size_t size() { return headerSize+audioBytes-truncated; }
    size_t write(uint8_t *p,size_t n) { memcpy(header,p,n); return n; }
    size_t read(uint8_t *p,size_t n) {
        memcpy(p,header,n);
        if(corrupt) p[0]=0;
        return n;
    }
} recording;
struct Storage {
    bool remove(const String&) { return true; }
    bool exists(const String&) { return false; }
    bool rename(const String&,const String&) {
        assert(recording.flushed && !recording.open);
        return renameOK;
    }
    File open(const String&,int) { return {}; }
} disk;
auto storage=&disk;
void rememberOrder(const String &) {}
String publishedPath(const String&) { return "clip.wav"; }
void startAccessPoint() { wifiReady=true; }
bool stopWiFi() { wifiReady=false; return true; }
""" + section("void put16(", "String clipPath(") + section("bool publishClip(", "void recoverClips(") + section("bool finishRecording(", "void runAudio(") + section("void updateWiFiPower(", "#ifdef MIMO_POCKET_HEADLESS\nvoid ") + r"""
int main() {
    for(bool sd:{false,true}) for(int mode=0;mode<7;++mode) {
        useSd=sd;
        audioBytes=mode==1?0:128;
        truncated=mode==2;
        corrupt=mode==3;
        renameOK=mode!=4;
        writeOK=mode!=5;
        recording={};
        fillWavHeader(header,0);
        roundOffRequested=false;
        fault.clear();
        bool saved=finishRecording(mode!=6);
        assert(saved==(mode==0 || (mode==5 && !sd) || mode==6));
        assert(roundOffRequested==(saved && mode!=6));
        assert(fault.empty()==saved);
    }
    deviceTags.count=4;
    for (bool available:{true,false}) {
        displaySleeping=true; touch=available; recording={};
        roundOffRequested=false;
        assert(finishRecording(true));
        assert(roundOffRequested==!available);
        assert(offeredTags.count==(available ? 4 : 0));
        assert(displaySleeping && !tagFinished && !tagShownAt && savedAt);
        if(available) assert(!strcmp(savedClipId,"1234567890-abcdef12"));
    }
    for (bool busy : {false,true}) {
        syncStartedAt=0;
        updateWiFiPower(100,busy);
        assert(!wifiReady);
        syncStartedAt=101;
        updateWiFiPower(101,busy);
        assert(wifiReady);
        syncStartedAt=0;
        updateWiFiPower(102,busy);
        assert(!wifiReady);
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "shutdown"
    subprocess.run(["c++", "-std=c++20", "-x", "c++", "-", "-o", exe], input=program, text=True, check=True)
    subprocess.run([exe], check=True)
