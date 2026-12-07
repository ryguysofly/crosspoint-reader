add_executable(InfiniteHeroTest
  InfiniteHeroTest.cpp
  ${REPO_ROOT}/lib/InfiniteHero/InfiniteHero.cpp
)

target_include_directories(InfiniteHeroTest PRIVATE
  ${REPO_ROOT}/lib/InfiniteHero
)

target_link_libraries(InfiniteHeroTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(InfiniteHeroTest)
