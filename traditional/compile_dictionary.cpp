#include <libime/pinyin/pinyindictionary.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

int main() {
    using namespace libime;
    PinyinDictionary dict;
    std::ofstream mixed("data/mixed.tsv", std::ios::binary);
    std::ofstream binary("data/sc.dict", std::ios::binary);
    mixed.exceptions(std::ios::failbit | std::ios::badbit);
    binary.exceptions(std::ios::failbit | std::ios::badbit);
    size_t accepted = 0, rejected = 0;
    for (std::string line; std::getline(std::cin, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        std::istringstream row(line);
        std::string text, reading, extra;
        float cost;
        if (!(row >> text >> reading >> cost) || row >> extra) return 1;
        try {
            dict.addWord(PinyinDictionary::SystemDict, reading, text, cost);
            ++accepted;
        } catch (const std::invalid_argument &) {
            mixed << line << '\n';
            ++rejected;
        }
    }
    if (!std::cin.eof() || !accepted) return 1;
    dict.save(PinyinDictionary::SystemDict, binary, PinyinDictFormat::Binary);
    binary.close();
    mixed.close();
    std::cout << accepted << " dictionary entries, " << rejected << " rule-only entries\n";
}
