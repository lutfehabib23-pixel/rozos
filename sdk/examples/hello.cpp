// rozOS SDK — C++ with the standard library.  x86_64-rozos-g++ hello.cpp -o hello_cpp
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

int main()
{
    std::vector<std::string> words = {"rozOS", "C++", "GCC", "SDK"};
    std::sort(words.begin(), words.end());
    for (const auto &w : words) std::cout << w << '\n';
    return 0;
}
