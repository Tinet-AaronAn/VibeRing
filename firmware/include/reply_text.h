#pragma once
#include <string>

// A conservative display-only Markdown subset for short device previews.
namespace reply_text {
using std::string;
inline bool word(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
inline string inlineText(const string& s, unsigned depth = 0) {
  string out;
  for (size_t i=0; i<s.size();) {
    const char c=s[i];
    if (depth < 3 && (c=='[' || (c=='!' && i+1<s.size() && s[i+1]=='['))) {
      const size_t start=i+(c=='!'?2:1), end=s.find("](",start);
      if (end!=string::npos && s.find('[',start)>end && s.find(']',start)==end) {
        size_t j=end+2; int nesting=1;
        while (j<s.size() && nesting) { if (s[j]=='(') ++nesting; if (s[j]==')') --nesting; ++j; }
        if (!nesting) {
          if (end>start) out+=inlineText(s.substr(start,end-start),depth+1);
          else out.append(s,end+2,j-end-3);
          i=j; continue;
        }
      }
    }
    if (c=='`' || c=='*' || c=='_') {
      size_t start=i+1;
      while (start<s.size() && s[start]==c) ++start;
      size_t n=start-i, end=s.find(s.substr(i,n),start);
      if (end!=string::npos && end>start && (c=='`' || (s[start]!=' ' && s[end-1]!=' ' &&
          (c!='_' || ((!i || !word(s[i-1])) && (end+n==s.size() || !word(s[end+n]))))))) {
        if (c=='`' || depth>=3) out.append(s,start,end-start);
        else out+=inlineText(s.substr(start,end-start),depth+1);
        i=end+n;
      } else { out.append(s,i,n); i=start; }
      continue;
    }
    out+=c; ++i;
  }
  return out;
}
template<class Append> void render(const string& raw, Append append) {
  string fence;
  for (size_t pos=0; pos<raw.size();) {
    size_t end=raw.find_first_of("\r\n",pos);
    string line=raw.substr(pos,end-pos);
    pos=end==string::npos?raw.size():end+1;
    if (end!=string::npos && raw[end]=='\r' && pos<raw.size() && raw[pos]=='\n') ++pos;
    for (char& c:line) if (c=='\t') c=' ';
    size_t left=line.find_first_not_of(' ');
    if (left==string::npos) continue;
    if (!fence.empty()) {
      size_t close=line.find_first_not_of(fence[0],left);
      if (line.compare(left,fence.size(),fence)==0 && (close==string::npos || line.find_first_not_of(' ',close)==string::npos)) fence.clear();
      else append(line);
      continue;
    }
    line.erase(line.find_last_not_of(' ')+1); line.erase(0,left);
    while (line.compare(0,2,"> ")==0) line.erase(0,2);
    if (line.empty()) continue;
    if (line.find('|')!=string::npos && line.find_first_not_of("| :-")==string::npos &&
        line.find("---")!=string::npos) continue;
    char first=line[0]; size_t run=line.find_first_not_of(first);
    if ((first=='`'||first=='~') && run>=3 && line.size()>=3 && (run==string::npos || line.find(first,run)==string::npos)) { fence=line.substr(0,run); continue; }
    if ((first=='-'||first=='*'||first=='_'||first=='=') && line.size()>=3 && run==string::npos) continue;
    if (first=='#' && run<=6 && line[run]==' ') line.erase(0,run+1);
    else if ((first=='*'||first=='+') && line.size()>1 && line[1]==' ') line[0]='-';
    else if (first=='|' && line.back()=='|' && line.size()>2) {
      line=line.substr(1,line.size()-2); size_t start=line.find_first_not_of(' ');
      if (start==string::npos) continue;
      line.erase(line.find_last_not_of(' ')+1); line.erase(0,start);
    }
    auto text=inlineText(line); if (!text.empty()) append(text);
  }
}
} // namespace reply_text
