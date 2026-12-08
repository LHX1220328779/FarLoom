// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace farloom_text {
constexpr size_t clipboard_limit=16384;
// Scalar-value UTF-8 only: reject NUL, overlong, surrogate and truncated input.
inline bool valid(std::string_view text,size_t maximum,bool allowEmpty=true) {
    if (text.size()>maximum || (!allowEmpty && text.empty())) return false;
    size_t i=0;
    while(i<text.size()) {
        const auto c=uint8_t(text[i++]); uint32_t code=0,min=0; size_t n=0;
        if(c<0x80) {if(!c) return false; continue;}
        if(c>=0xc2 && c<=0xdf) {code=c&31; n=1; min=0x80;}
        else if(c>=0xe0 && c<=0xef) {code=c&15; n=2; min=0x800;}
        else if(c>=0xf0 && c<=0xf4) {code=c&7; n=3; min=0x10000;}
        else return false;
        if(n>text.size()-i) return false;
        while(n--) {const auto next=uint8_t(text[i++]); if((next&0xc0)!=0x80) return false; code=(code<<6)|(next&63);}
        if(code<min || code>0x10ffff || (code>=0xd800 && code<=0xdfff)) return false;
    }
    return true;
}
inline bool token(std::string_view value) {
    if(value.empty() || value.size()>128) return false;
    for(unsigned char c:value) if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.' || c==':')) return false;
    return true;
}
}
