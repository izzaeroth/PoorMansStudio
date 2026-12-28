#pragma once
#include <charconv>
#include <utility>
#include <string>
#include <string_view>
#include <unordered_set>

namespace mw::serialization::detail
{
    // Validate before handing normalized JSON to the existing format migrations.
    class ProjectJson
    {
        std::string_view input;
        std::size_t pos = 0;
        std::string normalized;
        bool format = false, version = false, tracks = false;
        char peek() const { return pos < input.size() ? input[pos] : '\0'; }
        void space() { while (peek()==' ' || peek()=='\t' || peek()=='\r' || peek()=='\n') ++pos; }
        bool take(char c)
        {
            if (peek()!=c) return false;
            normalized += c;
            ++pos;
            return true;
        }
        bool digits()
        {
            auto start = pos;
            while (peek()>='0' && peek()<='9') take(peek());
            return pos != start;
        }
        bool string()
        {
            if (!take('"')) return false;
            while (pos < input.size())
            {
                if (take('"')) return true;
                if (static_cast<unsigned char>(peek()) < 32) return false;
                if (!take('\\')) { take(peek()); continue; }
                if (take('u'))
                {
                    for (int i=0;i<4;++i)
                    {
                        if (std::string_view("0123456789abcdefABCDEF").find(peek()) == std::string_view::npos) return false;
                        take(peek());
                    }
                }
                else if (std::string_view("\"\\/bfnrt").find(peek()) != std::string_view::npos) take(peek());
                else return false;
            }
            return false;
        }
        enum class Context { other, tracks, track, objects };
        bool value(int depth, Context context=Context::other)
        {
            if (depth>96) return false;
            space();
            if (peek()=='"') return string();
            if (take('{'))
            {
                space();
                if (take('}')) return true;
                std::unordered_set<std::string> keys;
                do
                {
                    space();
                    auto start=normalized.size();
                    if (!string()) return false;
                    auto key=normalized.substr(start+1, normalized.size()-start-2);
                    if (!keys.insert(key).second) return false;
                    space();
                    if (!take(':')) return false;
                    space();
                    start=normalized.size();
                    const bool rootTracks=depth==0 && key=="tracks";
                    const bool objectList = (context == Context::track && key=="notes")
                        || (depth==0 && (key=="audioClips" || key=="sequences"));
                    if ((rootTracks || objectList) && peek()!='[') return false;
                    if (!value(depth+1, rootTracks ? Context::tracks :
                                  objectList ? Context::objects : Context::other)) return false;
                    if (depth==0)
                    {
                        auto token=std::string_view(normalized).substr(start);
                        if (key=="format") format=token=="\"MusicWorkstationProject\"";
                        if (key=="version")
                        {
                            int n=0;
                            auto r=std::from_chars(token.data(),token.data()+token.size(),n);
                            version=r.ec==std::errc{} && r.ptr==token.data()+token.size() && n>=9 && n<=22;
                        }
                        if (rootTracks) tracks=true;
                    }
                    space();
                } while (take(','));
                return take('}');
            }
            if (take('['))
            {
                space();
                if (take(']')) return true;
                do
                {
                    space();
                    if ((context==Context::tracks || context==Context::objects) && peek()!='{') return false;
                    if (!value(depth+1, context==Context::tracks ? Context::track : Context::other)) return false;
                    space();
                } while (take(','));
                return take(']');
            }
            for (std::string_view word : {"true","false","null"})
                if (input.substr(pos,word.size())==word)
                {
                    normalized+=word;
                    pos+=word.size();
                    return true;
                }
            take('-');
            if (!take('0') && !digits()) return false;
            if (take('.') && !digits()) return false;
            if (take('E') || take('e'))
            {
                if (!take('+')) take('-');
                if (!digits()) return false;
            }
            return true;
        }
    public:
        explicit ProjectJson(std::string_view data) : input(data) {}
        std::string parse()
        {
            if (input.starts_with("\xef\xbb\xbf")) pos=3;
            space();
            if (peek()!='{' || !value(0)) return {};
            space();
            if (pos!=input.size() || !format || !version || !tracks) return {};
            return std::move(normalized);
        }
    };
}
