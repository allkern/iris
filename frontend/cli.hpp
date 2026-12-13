/*
    This file is part of the Iris PlayStation 2 emulator project.
    Hosted at https://github.com/allkern/iris

    MIT License

    Copyright (c) 2026 Allkern/Lycoder (Lisandro Alarcón)

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
*/

#pragma once

#include <functional>
#include <string>
#include <vector>

namespace iris {

struct Instance;

namespace cli {

struct Override {
    const void* field = nullptr;
    const char* option = "";
    std::function <void(bool)> apply;
    std::function <bool()> active;
};

struct State {
    std::vector <std::function <void(Instance*)>> pending = {};
    std::vector <Override> overrides = {};
    std::vector <std::string> shaders = {};
    std::string open_path = "";
    std::string script_path = "";
    bool portable = false;
    bool reset_settings = false;
};

bool quick_exit(int argc, const char* argv[]);
bool parse(Instance* iris, int argc, const char* argv[]);
void apply(Instance* iris);
void unapply(Instance* iris);
void reapply(Instance* iris);
void boot(Instance* iris);

void print_help();
void print_version();

}

}
