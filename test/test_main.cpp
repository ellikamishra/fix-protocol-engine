#include <cstdio>

// Declared in test_parser.cpp and test_session.cpp
extern void run_parser_tests();
extern void run_session_tests();

int main() {
    std::printf("============================================\n");
    std::printf("  FIX Engine Test Suite\n");
    std::printf("============================================\n");

    run_parser_tests();
    run_session_tests();

    std::printf("\n============================================\n");
    std::printf("  All tests passed!\n");
    std::printf("============================================\n");
    return 0;
}
