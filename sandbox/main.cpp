#include <iostream>

#include "async_logger/formatter.hpp"
using namespace async_logger;
int main(){
    Formatter formatter;
    Log log;
    log.message = "Hello, World!";
    std::string output;
    formatter.format(log, output);
    std::cout<< output << std::endl;
    return 0;
}