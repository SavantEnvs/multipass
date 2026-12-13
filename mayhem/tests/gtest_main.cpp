// gtest main for upstream's unit tests that mayhem/build.sh compiles (tests/unit/main.cpp minus
// MockStandardPaths, which none of the compiled tests use and which needs the mock closure).
#include <QCoreApplication>

#include <gtest/gtest.h>

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("multipass_cpp_tests");

    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
