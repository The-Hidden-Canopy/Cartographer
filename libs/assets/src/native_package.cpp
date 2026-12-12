#include <carto/assets/native_package.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <stdexcept>
#ifdef CARTO_NATIVE_ZSTD
#include <zstd.h>
#endif

namespace carto::assets {
namespace {
using Bytes = std::vector<std::uint8_t>;
constexpr std::array<std::uint8_t,8> magic{'C','T','P','K','B','0','0','1'};
constexpr std::size_t header = 44;
template<class T> core::Result<T> fail(std::string message) {
    return core::Result<T>::failure({core::ErrorCode::validation_failed,std::move(message)});
}
void put(Bytes& b, std::uint64_t v, unsigned n) {
    for (unsigned i=0;i<n;++i) b.push_back(static_cast<std::uint8_t>(v>>(8*i)));
}
void digest(Bytes& b,const Sha256Digest& h) { b.insert(b.end(),h.bytes.begin(),h.bytes.end()); }
struct Cursor {
    std::span<const std::uint8_t> b; std::size_t p{};
    auto take(std::size_t n) {
        if(n>b.size()-p) throw std::runtime_error("truncated index");
        auto s=b.subspan(p,n); p+=n; return s;
    }
    std::uint64_t get(unsigned n) {
        auto s=take(n); std::uint64_t v=0;
        for(unsigned i=0;i<n;++i) v|=std::uint64_t(s[i])<<(8*i);
        return v;
    }
    Sha256Digest hash() { Sha256Digest h; auto s=take(32); std::copy(s.begin(),s.end(),h.bytes.begin()); return h; }
};
bool valid_name(std::string_view s) {
    if(s.empty()||s.size()>1024||s.front()=='/'||s.back()=='/') return false;
    std::size_t start=0;
    while(start<s.size()) {
        auto end=s.find('/',start); if(end==s.npos) end=s.size();
        auto part=s.substr(start,end-start);
        if(part.empty()||part=="."||part=="..") return false;
        for(char ch:part) {
            auto c=static_cast<unsigned char>(ch);
            if(c<32||c==127||c=='\\'||c==':'||c==0) return false;
        }
        start=end+1;
    }
    return true;
}
Bytes get_bytes(std::istream& in,std::size_t n) {
    Bytes b(n);
    if(n&&!in.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(n)))
        throw std::runtime_error("short package read");
    return b;
}
}
core::Result<Bytes> encode_native_package(std::span<const NativeInput> inputs) {
    try {
        if(inputs.empty()||inputs.size()>kNativeMaxEntries) return fail<Bytes>("entry count");
        std::vector<NativeInput> sorted(inputs.begin(),inputs.end());
        std::sort(sorted.begin(),sorted.end(),[](auto& a,auto& b){return a.name<b.name;});
        Bytes index,payload; put(index,sorted.size(),4);
        std::uint64_t total=0; std::string previous;
        for(auto& e:sorted) {
            if(!valid_name(e.name)||e.name==previous||e.bytes.size()>kNativeMaxBytes-total) return fail<Bytes>("entry name or size");
            previous=e.name; total+=e.bytes.size();
            put(index,e.name.size(),4); index.insert(index.end(),e.name.begin(),e.name.end());
            put(index,e.bytes.size(),8); digest(index,sha256(e.bytes));
            put(index,(e.bytes.size()+kNativeBlockBytes-1)/kNativeBlockBytes,4);
            for(std::size_t pos=0;pos<e.bytes.size();) {
                auto raw=e.bytes.subspan(pos,std::min<std::size_t>(kNativeBlockBytes,e.bytes.size()-pos));
                auto stored=raw; std::uint32_t codec=0;
#ifdef CARTO_NATIVE_ZSTD
                Bytes compressed(ZSTD_compressBound(raw.size()));
                auto size=ZSTD_compress(compressed.data(),compressed.size(),raw.data(),raw.size(),3);
                if(ZSTD_isError(size)) return fail<Bytes>("compression failed");
                if(size<raw.size()) { stored=std::span<const std::uint8_t>(compressed.data(),size); codec=1; }
#endif
                put(index,payload.size(),8); put(index,stored.size(),4); put(index,raw.size(),4); put(index,codec,4);
                digest(index,sha256(raw)); payload.insert(payload.end(),stored.begin(),stored.end());
                pos+=raw.size();
            }
            if(index.size()>kNativeMaxIndex) return fail<Bytes>("index budget");
        }
        Bytes out(magic.begin(),magic.end()); put(out,index.size(),4); digest(out,sha256(index));
        out.insert(out.end(),index.begin(),index.end()); out.insert(out.end(),payload.begin(),payload.end());
        return core::Result<Bytes>::success(std::move(out));
    } catch(const std::exception& e) { return fail<Bytes>(e.what()); }
}
core::Result<NativeIndex> read_native_index(std::istream& in) {
    try {
        in.clear(); in.seekg(0,std::ios::end); auto end=in.tellg();
        if(end<static_cast<std::streamoff>(header)||end>static_cast<std::streamoff>(kNativeMaxBytes+kNativeMaxIndex+header)) return fail<NativeIndex>("package size");
        in.seekg(0); auto h=get_bytes(in,header); Cursor hc{h};
        auto m=hc.take(8); if(!std::equal(m.begin(),m.end(),magic.begin())) return fail<NativeIndex>("package magic");
        auto n=hc.get(4); auto expected=hc.hash();
        if(n<4||n>kNativeMaxIndex||n>static_cast<std::uint64_t>(end)-header) return fail<NativeIndex>("index size");
        auto data=get_bytes(in,static_cast<std::size_t>(n));
        if(sha256(data)!=expected) return fail<NativeIndex>("index digest");
        Cursor c{data}; auto count=c.get(4); if(!count||count>kNativeMaxEntries) return fail<NativeIndex>("entry count");
        NativeIndex result; result.payload_offset=header+n;
        const auto payload_bytes=static_cast<std::uint64_t>(end)-result.payload_offset;
        std::uint64_t offset=0, total=0; std::string previous;
        for(std::uint64_t i=0;i<count;++i) {
            NativeEntry e; auto name_size=c.get(4); if(name_size>1024) return fail<NativeIndex>("name size");
            auto name=c.take(static_cast<std::size_t>(name_size)); e.name.assign(name.begin(),name.end());
            if(!valid_name(e.name)||(!previous.empty()&&e.name<=previous)) return fail<NativeIndex>("entry order/name");
            previous=e.name; e.bytes=c.get(8); e.digest=c.hash(); auto blocks=c.get(4);
            if(e.bytes>kNativeMaxBytes-total||blocks!=(e.bytes+kNativeBlockBytes-1)/kNativeBlockBytes) return fail<NativeIndex>("entry bytes/block count");
            total+=e.bytes; std::uint64_t raw_total=0;
            for(std::uint64_t j=0;j<blocks;++j) {
                NativeBlock b; b.offset=c.get(8); b.stored=static_cast<std::uint32_t>(c.get(4)); b.raw=static_cast<std::uint32_t>(c.get(4)); b.codec=static_cast<std::uint32_t>(c.get(4)); b.digest=c.hash();
                if(b.offset!=offset||!b.stored||b.stored>payload_bytes-offset||
                    b.raw!=std::min<std::uint64_t>(kNativeBlockBytes,e.bytes-raw_total)||
                    b.stored>b.raw||b.codec>1||(b.codec==0&&b.stored!=b.raw)) return fail<NativeIndex>("block bounds or codec");
                raw_total+=b.raw; offset+=b.stored; e.blocks.push_back(b);
            }
            if(raw_total!=e.bytes) return fail<NativeIndex>("entry length");
            result.entries.push_back(std::move(e));
        }
        if(c.p!=data.size()||offset!=payload_bytes) return fail<NativeIndex>("trailing data");
        return core::Result<NativeIndex>::success(std::move(result));
    } catch(const std::exception& e) { return fail<NativeIndex>(e.what()); }
}
core::Result<Bytes> read_native_entry(std::istream& in,std::string_view name) {
    try {
        auto index=read_native_index(in); if(!index) return core::Result<Bytes>::failure(index.error());
        auto& entries=index.value().entries;
        auto it=std::lower_bound(entries.begin(),entries.end(),name,[](auto& e,auto n){return e.name<n;});
        if(it==entries.end()||it->name!=name) return fail<Bytes>("entry missing");
        Bytes result; result.reserve(static_cast<std::size_t>(it->bytes));
        for(auto& b:it->blocks) {
            in.seekg(static_cast<std::streamoff>(index.value().payload_offset+b.offset));
            auto stored=get_bytes(in,b.stored); Bytes raw;
            if(b.codec==0) raw=std::move(stored);
            else {
#ifdef CARTO_NATIVE_ZSTD
                if(ZSTD_findFrameCompressedSize(stored.data(),stored.size())!=stored.size()) return fail<Bytes>("frame extent");
                raw.resize(b.raw);
                auto size=ZSTD_decompress(raw.data(),raw.size(),stored.data(),stored.size());
                if(ZSTD_isError(size)||size!=raw.size()) return fail<Bytes>("decompression failed");
#else
                return fail<Bytes>("Zstandard unavailable");
#endif
            }
            if(raw.size()!=b.raw||sha256(raw)!=b.digest) return fail<Bytes>("block digest");
            result.insert(result.end(),raw.begin(),raw.end());
        }
        if(result.size()!=it->bytes||sha256(result)!=it->digest) return fail<Bytes>("entry digest");
        return core::Result<Bytes>::success(std::move(result));
    } catch(const std::exception& e) { return fail<Bytes>(e.what()); }
}
}
