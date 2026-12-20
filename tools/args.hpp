#pragma once

// Minimal "--key value" argument parsing shared by the command-line tools.

#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <vector>

class Args {
public:
    Args(int argc, char** argv, const std::string& usage) : usage_(usage) {
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "-h" || a == "--help") die("");
            if (a.rfind("--", 0) == 0) {
                if (i + 1 >= argc) die("missing value for " + a);
                options_[a.substr(2)] = argv[++i];
            } else {
                positional_.push_back(a);
            }
        }
    }

    const std::string& positional(size_t i) const {
        if (i >= positional_.size()) die("missing argument");
        return positional_[i];
    }
    size_t count() const { return positional_.size(); }
    std::string get(const std::string& key, const std::string& fallback) const {
        auto it = options_.find(key);
        return it == options_.end() ? fallback : it->second;
    }
    int get_int(const std::string& key, int fallback) const { return std::stoi(get(key, std::to_string(fallback))); }
    double get_double(const std::string& key, double fallback) const {
        auto it = options_.find(key);
        return it == options_.end() ? fallback : std::stod(it->second);
    }

    [[noreturn]] void die(const std::string& msg) const {
        if (!msg.empty()) std::cerr << "error: " << msg << "\n";
        std::cerr << usage_;
        std::exit(msg.empty() ? 0 : 2);
    }

private:
    std::string usage_;
    std::map<std::string, std::string> options_;
    std::vector<std::string> positional_;
};
