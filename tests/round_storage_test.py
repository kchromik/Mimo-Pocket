"""Exercise the actual round boot and settings code against a simulated SD card."""
from pathlib import Path
import subprocess
import tempfile

src = (Path(__file__).resolve().parents[1] / 'firmware/MimoPocket/Recorder.cpp').read_text()


def section(start, end):
    return src[src.index(start):src.index(end, src.index(start))]


# There is deliberately no LittleFS or Preferences mock. Neither must be
# reachable by the round storage policy, including when the card fails.
program = r"""
#include <cassert>
#include <cstdint>
#include <string>
#define MIMO_POCKET_ROUND
constexpr int sdClock=14,sdCommand=17,sdData=16,SDMMC_FREQ_DEFAULT=20000,CARD_NONE=0;
constexpr uint32_t reserveBytes=128*1024;
constexpr char folder[]="/recordings";
using String=std::string;
bool sdReady=false;
String fault;
int recovered=0, response=0;
void recoverClips(){++recovered;}
struct File {
    bool directory;
    operator bool() const {return true;}
    bool isDirectory(){return directory;}
    void close(){}
};
struct Card {
    bool pins=true,mounted=true,available=true,folderExists=true,creatable=true,directory=true;
    uint64_t capacity=8ULL<<30,used=0;
    bool setPins(int a,int b,int c){assert(a==14 && b==17 && c==16);return pins;}
    bool begin(const char *path,bool oneBit,bool format,int freq){
        assert(String(path)=="/sdcard" && oneBit && !format && freq==SDMMC_FREQ_DEFAULT);
        return mounted;
    }
    int cardType(){return available?1:CARD_NONE;}
    uint64_t totalBytes(){return capacity;}
    uint64_t usedBytes(){return used;}
    bool exists(const char *){return folderExists;}
    bool mkdir(const char *){return creatable;}
    File open(const char *){return File{directory};}
} SD_MMC;
Card *storage=nullptr;
struct Server { String value; String arg(const char *) {return value;} } server;
bool allowRequest(bool=false){return true;}
void error(int code,const String&){response=code;}
void json(int code,const String& body){assert(body=="{\"useSd\":1}"); response=code;}
""" + section('#ifdef MIMO_POCKET_ROUND\n// The round recorder', 'bool micReady') + section(
    'uint64_t totalStorage()', 'bool startAudio('
).split('#ifdef MIMO_POCKET_ROUND')[0] + section(
    'void mountStorage()', 'void printAccessPoint()'
) + section('void getSettings()', 'void sendOutputSettings()') + r"""
int main(){
    static_assert(useSd);
    for(int mode=0;mode<9;mode++){
        storage=nullptr;
        sdReady=false;
        recovered=0;
        fault="";
        SD_MMC={};
        switch(mode){
        case 0:SD_MMC.pins=false;break;
        case 1:SD_MMC.mounted=false;break;
        case 2:SD_MMC.available=false;break;
        case 3:SD_MMC.capacity=0;break;
        case 4:SD_MMC.folderExists=SD_MMC.creatable=false;break;
        case 5:SD_MMC.directory=false;break;
        case 6:SD_MMC.used=SD_MMC.capacity-102400;break;
        case 7:SD_MMC.folderExists=false;break;
        }
        mountStorage();
        if(mode<6)assert(!storage && !fault.empty() && !recovered);
        else {
            assert(storage==&SD_MMC && recovered==1);
            assert(mode==6 ? fault==fullCard : fault.empty());
        }
        assert(!hasRecordingSpace(0,0));
        assert(!hasRecordingSpace(100,200));
        assert(!hasRecordingSpace(reserveBytes+512,0));
        assert(hasRecordingSpace(reserveBytes+513,0));
        getSettings();assert(response==200);
        for(auto value:{"0","1","","-1"}){
            server.value=value;
            saveSettings();
            assert(response==(server.value=="1"?200:400));
        }
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'round-storage'
    subprocess.run(['c++', '-std=c++20', '-x', 'c++', '-', '-o', exe], input=program, text=True, check=True)
    subprocess.run([exe], check=True)
