#include "launcher.h"
#include <chrono>
#include <memory>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#include <stdio.h>
#include <fcntl.h>
#endif

namespace {
// Original archives verified against fs_q3aStockChecksums and ZIP entry CRCs.
// Pin whole files so the launcher never needs to unpack untrusted content.
struct Stock { size_t size; const char* hash; };
constexpr Stock stock[] = {
    {479493658,"b1abf934f5e215fec94e1a5805653272bd38512eb3ae06e0a8d3b4c98197c347"}, // pak0.pk3
    {374405,"d4ffd60b4b414c3419499e321b6f5c2e933cf082df85823ad2d6ae2f803e1682"}, // pak1.pk3
    {7511182,"ccae938a2f13a03b24902d675181d516a431699701ed88023a307f34b5bcd58c"}, // pak2.pk3
    {276305,"d03c0a0e06b99f9ecca2be7389f57faed406e85f7c09b9c56afdfa53ba25e312"}, // pak3.pk3
    {9600350,"af5f6d5c82fe4440ae0bb660f0648d1fa1731a9e8305a9eb652aa243428697f1"}, // pak4.pk3
    {191872,"69f87070ca7719e252a3ba97e6483f6663939c987ede550d1268d4d9a07b45bc"}, // pak5.pk3
    {7346884,"bb4f0ae2bf603b050fb665436d3178ce7c1c20360e67bacf7c14d93daff38daf"}, // pak6.pk3
    {320873,"de6283ce23e3486a2622c5dbf73d3721a59f24debd380e90f43a97d952fea283"}, // pak7.pk3
    {454478,"812c9e97f231e89cefede3848c6110b7bd34245093af6f22c2cacde3e6b15663"}, // pak8.pk3
};
string filename(int i) { return "pak"+std::to_string(i)+".pk3"; }

// Stream pak0 in bounded memory, including the read-back after copying.
bool matches(const fs::path& file,int index) {
    std::error_code ec;
    if(linked(file) || !fs::is_regular_file(file,ec) || fs::file_size(file,ec)!=stock[index].size) return false;
    std::ifstream in(file,std::ios::binary);
    if(!in) return false;
    unsigned char digest[32];
#ifdef _WIN32
    struct Hash {
        BCRYPT_ALG_HANDLE alg=nullptr;
        BCRYPT_HASH_HANDLE handle=nullptr;
        ~Hash(){if(handle) BCryptDestroyHash(handle); if(alg) BCryptCloseAlgorithmProvider(alg,0);}
    } hash;
    require(!BCryptOpenAlgorithmProvider(&hash.alg,BCRYPT_SHA256_ALGORITHM,nullptr,0) &&
            !BCryptCreateHash(hash.alg,&hash.handle,nullptr,0,nullptr,0,0),"SHA-256 unavailable");
#else
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    require(hash && EVP_DigestInit_ex(hash.get(),EVP_sha256(),nullptr),"SHA-256 unavailable");
#endif
    vector<unsigned char> buffer(256*1024);
    for(size_t left=stock[index].size;left;) {
        auto n=std::min(left,buffer.size());
        if(!in.read(reinterpret_cast<char*>(buffer.data()),n)) return false;
#ifdef _WIN32
        require(!BCryptHashData(hash.handle,buffer.data(),ULONG(n),0),"SHA-256 failed");
#else
        require(EVP_DigestUpdate(hash.get(),buffer.data(),n),"SHA-256 failed");
#endif
        left-=n;
    }
    if(in.peek()!=EOF || in.bad()) return false;
#ifdef _WIN32
    require(!BCryptFinishHash(hash.handle,digest,sizeof(digest),0),"SHA-256 failed");
#else
    require(EVP_DigestFinal_ex(hash.get(),digest,nullptr),"SHA-256 failed");
#endif
    string hex;
    for(auto byte:digest) {
        constexpr char digits[]="0123456789abcdef";
        hex+=digits[byte>>4];
        hex+=digits[byte&15];
    }
    // Both pak0 variants pass ZIP CRC validation and have engine checksum 1566731103.
    constexpr char alternatePak0[]="7ce8b3910620cd50a09e4f1100f426e8c6180f68895d589f80e6bd95af54bcae";
    return hex==stock[index].hash || (index==0 && hex==alternatePak0);
}

void checkDestination(const fs::path& dir) {
    require(!linked(dir) && (!fs::exists(dir) ||
        (fs::is_directory(dir) && fs::canonical(dir).parent_path()==fs::canonical(dir.parent_path()))),
        "Unsafe q3a folder");
}
}

// UI hint only. Do not hash 500 MB on every launch; the importer still
// verifies each archive before use.
bool hasStockPacks(const fs::path& root) {
    std::error_code ec;
    for(int i=0;i<9;++i) {
        auto file=root/"q3a"/filename(i);
        if(!fs::is_regular_file(file,ec) || fs::file_size(file,ec)!=stock[i].size) return false;
    }
    return true;
}

PackPlan findPacks(const fs::path& root,const fs::path& selected) {
    PackPlan base;
    base.destination=root/"q3a";
    checkDestination(base.destination);
    vector<int> missing;
    for(int i=0;i<9;i++) {
        auto path=base.destination/filename(i);
        if(linked(path)) base.conflicts++;
        else if(!fs::exists(path)) missing.push_back(i);
        else if(matches(path,i)) base.installed++;
        else base.conflicts++;
    }
    if(missing.empty()) return base;
    auto sources=selected.empty()?steamPaths(true):vector<fs::path>{selected};
    if(selected.empty()) sources.push_back(root);
    PackPlan best=base;
    for(auto& dir:sources) {
        std::error_code ec;
        PackPlan plan=base;
        plan.source=fs::is_directory(dir/"baseq3",ec)?dir/"baseq3":dir;
        for(int i:missing) {
            auto path=plan.source/filename(i);
            if(!fs::exists(path,ec)) continue;
            if(!matches(path,i)) {plan.invalid++;continue;}
            plan.files.push_back(i);
            plan.bytes+=stock[i].size;
        }
        if(!selected.empty() || plan.files.size()>best.files.size() ||
           (best.source.empty() && plan.invalid)) best=plan;
        if(best.files.size()==missing.size()) break;
    }
    return best;
}

void copyPacks(const PackPlan& plan,Progress progress) {
    if(plan.files.empty()) return;
    auto dir=plan.destination;
    checkDestination(dir);
    fs::create_directory(dir);
    checkDestination(dir);
    auto stage=dir/(".import-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(fs::create_directory(stage),"Cannot stage import");
    struct Cleanup {
        fs::path path;
        ~Cleanup(){std::error_code ec;fs::remove_all(path,ec);}
    } cleanup{stage};
    for(int i:plan.files) {
        auto name=filename(i);
        auto temp=stage/name;
        require(!linked(plan.source/name) && fs::file_size(plan.source/name)==stock[i].size,"Source changed");
        require(fs::copy_file(plan.source/name,temp) && matches(temp,i),"Verification failed for "+name);
        if(progress) progress(stock[i].size);
    }
    for(int i:plan.files) {
        auto name=filename(i);
        // Never replace a file created after the user confirmed the list.
#ifdef _WIN32
        bool ok=MoveFileW((stage/name).c_str(),(dir/name).c_str())!=0;
#else
        bool ok=renameat2(AT_FDCWD,(stage/name).c_str(),AT_FDCWD,(dir/name).c_str(),RENAME_NOREPLACE)==0;
#endif
        require(ok,"Cannot install "+name+" without overwriting files");
    }
}
