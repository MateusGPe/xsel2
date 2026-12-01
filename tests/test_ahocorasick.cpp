#include <catch2/catch_test_macros.hpp>

#include "common/ahocorasick.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>

TEST_CASE("AhoCorasick basic AddPattern, Find, and FindAny", "[ahocorasick]") {
  AhoCorasick ac;
  REQUIRE(ac.IsEmpty());
  REQUIRE_FALSE(ac.IsCompiled());

  const uint32_t id_he = ac.AddPattern("he");
  const uint32_t id_she = ac.AddPattern("she");
  const uint32_t id_his = ac.AddPattern("his");
  const uint32_t id_hers = ac.AddPattern("hers");

  REQUIRE(id_he == 0u);
  REQUIRE(id_she == 1u);
  REQUIRE(id_his == 2u);
  REQUIRE(id_hers == 3u);

  // Duplicate pattern returns original ID, empty pattern is ignored.
  REQUIRE(ac.AddPattern("she") == id_she);
  REQUIRE(ac.AddPattern("") == AhoCorasick::kInvalidPattern);
  REQUIRE(ac.PatternCount() == 4u);

  ac.Compile();
  REQUIRE(ac.IsCompiled());

  AhoCorasick::MatchList matches;
  REQUIRE(ac.Find("ushers", matches));
  REQUIRE(matches.size() == 3u);

  // "she" at [1, 4), "he" at [2, 4), "hers" at [2, 6)
  REQUIRE(matches[0].start == 1u);
  REQUIRE(matches[0].length == 3u);
  REQUIRE(matches[0].pattern_id == id_she);

  REQUIRE(matches[1].start == 2u);
  REQUIRE(matches[1].length == 2u);
  REQUIRE(matches[1].pattern_id == id_he);

  REQUIRE(matches[2].start == 2u);
  REQUIRE(matches[2].length == 4u);
  REQUIRE(matches[2].pattern_id == id_hers);

  AhoCorasick::MatchList any_matches;
  REQUIRE(ac.FindAny("ushers", any_matches));
  REQUIRE(any_matches.size() == 2u);
  REQUIRE(any_matches[0].pattern_id == id_she);
  REQUIRE(any_matches[1].pattern_id == id_hers);
}

TEST_CASE("AhoCorasick HasAnyPattern and HasAllPatterns", "[ahocorasick]") {
  AhoCorasick ac;
  ac.Compile();
  REQUIRE(ac.IsEmpty());
  REQUIRE_FALSE(ac.HasAnyPattern("anything"));
  REQUIRE(ac.HasAllPatterns("anything"));

  ac.Clear();
  REQUIRE_FALSE(ac.IsCompiled());
  ac.AddPattern("alpha");
  ac.AddPattern("beta");
  ac.AddPattern("gamma");
  ac.Compile();

  REQUIRE(ac.HasAnyPattern("xxbetayy"));
  REQUIRE_FALSE(ac.HasAnyPattern("xxdeltayy"));
  REQUIRE(ac.HasAllPatterns("gamma-alpha-beta"));
  REQUIRE_FALSE(ac.HasAllPatterns("gamma-alpha"));
}

TEST_CASE("AhoCorasick HasAllPatterns bitmask boundary and >64 fallback",
          "[ahocorasick]") {
  // Exact 64-pattern boundary
  {
    AhoCorasick ac64;
    std::string haystack;
    for (uint32_t i = 0; i < 64u; ++i) {
      std::string pat = "p_" + std::to_string(i) + "_";
      REQUIRE(ac64.AddPattern(pat) == i);
      haystack += pat;
    }
    ac64.Compile();
    REQUIRE(ac64.HasAllPatterns(haystack));
    REQUIRE_FALSE(ac64.HasAllPatterns("p_0_p_1_"));
  }

  // > 64 patterns fallback path
  {
    AhoCorasick ac80;
    std::string haystack;
    for (uint32_t i = 0; i < 80u; ++i) {
      std::string pat = "k_" + std::to_string(i) + "_";
      REQUIRE(ac80.AddPattern(pat) == i);
      haystack += pat;
    }
    ac80.Compile();
    REQUIRE(ac80.HasAllPatterns(haystack));
    REQUIRE_FALSE(ac80.HasAllPatterns(haystack.substr(0, haystack.size() - 5)));
  }
}

TEST_CASE("AhoCorasick handles full 256-byte alphabet without overflow",
          "[ahocorasick]") {
  AhoCorasick ac;
  for (uint32_t b = 0; b < 256u; ++b) {
    std::string pat(1, static_cast<char>(b));
    pat.push_back('!');
    ac.AddPattern(pat);
  }
  ac.Compile();
  REQUIRE(ac.AlphabetSize() == 257u);

  std::string probe;
  probe.push_back(static_cast<char>(0));
  probe.push_back('!');
  probe.push_back(static_cast<char>(255));
  probe.push_back('!');

  AhoCorasick::MatchList matches;
  REQUIRE(ac.Find(probe, matches));
  REQUIRE(matches.size() == 2u);
  REQUIRE(matches[0].pattern_id == 0u);
  REQUIRE(matches[1].pattern_id == 255u);
}

TEST_CASE("AhoCorasick handles very long pattern without stack overflow",
          "[ahocorasick]") {
  AhoCorasick ac;
  const std::string long_pat(20000u, 'x');
  ac.AddPattern(long_pat);
  ac.Compile();

  REQUIRE(ac.HasAnyPattern(long_pat));
  REQUIRE_FALSE(ac.HasAnyPattern(std::string(19999u, 'x')));
}

TEST_CASE("AhoCorasick handles duplicate patterns, empty inputs, and Clear reuse",
          "[ahocorasick]") {
  AhoCorasick ac;
  CHECK(ac.AddPattern("") == AhoCorasick::kInvalidPattern);
  const uint32_t p0 = ac.AddPattern("alpha");
  const uint32_t p0_dup = ac.AddPattern("alpha");
  CHECK(p0 == 0u);
  CHECK(p0_dup == p0);
  CHECK(ac.PatternCount() == 1u);

  ac.Compile();
  CHECK_THROWS_AS(ac.AddPattern("beta"), std::logic_error);
  CHECK_FALSE(ac.HasAnyPattern(""));
  CHECK_FALSE(ac.HasAllPatterns(""));

  ac.Clear();
  CHECK(ac.IsEmpty());
  CHECK_FALSE(ac.IsCompiled());
  CHECK(ac.AddPattern("gamma") == 0u);
  ac.Compile();
  CHECK(ac.HasAnyPattern("delta gamma"));
  CHECK_FALSE(ac.HasAnyPattern("delta alpha"));
}

TEST_CASE("AhoCorasick handles overlapping prefix/suffix chains and embedded NULs",
          "[ahocorasick][edge]") {
  AhoCorasick ac;
  const uint32_t id_a = ac.AddPattern("a");
  const uint32_t id_ab = ac.AddPattern("ab");
  const uint32_t id_abc = ac.AddPattern("abc");
  const uint32_t id_bc = ac.AddPattern("bc");
  const uint32_t id_c = ac.AddPattern("c");
  const std::string nul_pat("x\0y", 3);
  const uint32_t id_nul = ac.AddPattern(nul_pat);
  ac.Compile();

  AhoCorasick::MatchList matches;
  REQUIRE(ac.Find("abc", matches));
  REQUIRE(matches.size() == 5u);
  CHECK(matches[0].pattern_id == id_a);
  CHECK(matches[1].pattern_id == id_ab);
  CHECK(matches[2].pattern_id == id_abc);
  CHECK(matches[3].pattern_id == id_bc);
  CHECK(matches[4].pattern_id == id_c);

  const std::string hay("zzx\0yzz", 7);
  AhoCorasick::MatchList nul_matches;
  REQUIRE(ac.Find(hay, nul_matches));
  REQUIRE(nul_matches.size() == 1u);
  CHECK(nul_matches[0].pattern_id == id_nul);
  CHECK(nul_matches[0].start == 2u);
  CHECK(nul_matches[0].length == 3u);
}

TEST_CASE("AhoCorasick searching before Compile or after Clear throws logic_error",
          "[ahocorasick][edge]") {
  AhoCorasick ac;
  REQUIRE(ac.AddPattern("abc") == 0u);
  AhoCorasick::MatchList matches;
  CHECK_THROWS_AS(ac.Find("abc", matches), std::logic_error);
  CHECK_THROWS_AS(ac.FindAny("abc", matches), std::logic_error);
  CHECK_THROWS_AS(ac.HasAnyPattern("abc"), std::logic_error);
  CHECK(matches.empty());

  ac.Compile();
  REQUIRE(ac.Find("abc", matches));
  CHECK(matches.size() == 1u);

  ac.Clear();
  CHECK(ac.PatternCount() == 0u);
  CHECK(ac.AlphabetSize() == 1u);
  CHECK_THROWS_AS(ac.Find("abc", matches), std::logic_error);
  CHECK_THROWS_AS(ac.HasAllPatterns("abc"), std::logic_error);
}

TEST_CASE("AhoCorasick empty automaton, double Compile, FindAny suffix chain, and >64 patterns",
          "[ahocorasick][edge]") {
  AhoCorasick empty_ac;
  CHECK(empty_ac.AlphabetSize() == 1u);
  empty_ac.Compile();
  empty_ac.Compile();
  AhoCorasick::MatchList matches;
  CHECK_FALSE(empty_ac.Find("abc", matches));
  CHECK_FALSE(empty_ac.FindAny("abc", matches));

  AhoCorasick chain;
  for (const char *p : {"a", "ab", "abc", "bc", "c"}) {
    chain.AddPattern(p);
  }
  chain.Compile();
  chain.Compile();
  matches.push_back({999, 1, 1});
  REQUIRE(chain.FindAny("zzabc", matches));
  CHECK(matches.size() > 1u); // appends to existing MatchList
  CHECK(matches[0].start == 999u);

  // Out-of-alphabet byte resets failure link
  AhoCorasick reset_ac;
  reset_ac.AddPattern("ab");
  reset_ac.Compile();
  AhoCorasick::MatchList rmatches;
  REQUIRE(reset_ac.Find("a\xFF" "ab", rmatches));
  REQUIRE(rmatches.size() == 1u);
  CHECK(rmatches[0].start == 2u);

  // >64 patterns with HasAllPatterns on "" and repeated hits
  AhoCorasick many;
  std::string hay;
  for (int i = 0; i < 70; ++i) {
    const std::string pat = "p" + std::to_string(i) + "_";
    many.AddPattern(pat);
    hay += pat + pat;
  }
  many.Compile();
  CHECK_FALSE(many.HasAllPatterns(""));
  CHECK(many.HasAllPatterns(hay));
}

TEST_CASE("AhoCorasick reports every overlapping occurrence of one pattern",
          "[ahocorasick][edge]") {
  AhoCorasick ac;
  const uint32_t id = ac.AddPattern("aa");
  ac.Compile();

  AhoCorasick::MatchList matches;
  REQUIRE(ac.Find("aaaa", matches));
  REQUIRE(matches.size() == 3u);
  for (size_t i = 0; i < matches.size(); ++i) {
    CHECK(matches[i].pattern_id == id);
    CHECK(matches[i].start == i);
    CHECK(matches[i].length == 2u);
  }
}

TEST_CASE("AhoCorasick returns no matches for empty or non-matching haystacks",
          "[ahocorasick][edge]") {
  AhoCorasick ac;
  ac.AddPattern("needle");
  ac.Compile();

  AhoCorasick::MatchList matches;
  CHECK_FALSE(ac.Find("", matches));
  CHECK(matches.empty());
  CHECK_FALSE(ac.Find("needl", matches));
  CHECK(matches.empty());
  CHECK_FALSE(ac.FindAny("haystack without it", matches));
  CHECK(matches.empty());
  CHECK_FALSE(ac.HasAnyPattern("needl"));
}

TEST_CASE("AhoCorasick matches raw non-UTF-8 byte patterns",
          "[ahocorasick][edge]") {
  AhoCorasick ac;
  const std::string bad_pat("\xFF\xFE\x80", 3);
  const uint32_t id = ac.AddPattern(bad_pat);
  ac.Compile();

  const std::string hay = std::string("ok") + bad_pat + "\xC3";
  AhoCorasick::MatchList matches;
  REQUIRE(ac.Find(hay, matches));
  REQUIRE(matches.size() == 1u);
  CHECK(matches[0].pattern_id == id);
  CHECK(matches[0].start == 2u);
  CHECK(matches[0].length == 3u);
}


TEST_CASE("Expanded TDD: AhoCorasick empty patterns, single-byte, and Clear >64 reuse",
          "[ahocorasick][tdd][edge]") {
  AhoCorasick ac;
  // Empty pattern is ignored or handled safely without infinite loop
  ac.AddPattern("");
  const uint32_t id_a = ac.AddPattern("a");
  ac.Compile();

  AhoCorasick::MatchList matches;
  CHECK(ac.Find("aba", matches));
  REQUIRE(matches.size() == 2u);
  CHECK(matches[0].pattern_id == id_a);
  CHECK(matches[0].start == 0u);
  CHECK(matches[1].start == 2u);

  // Clear and re-populate with >64 patterns (fallback bitset/vector path)
  ac.Clear();
  std::string hay;
  for (int i = 0; i < 70; ++i) {
    const std::string pat = "p" + std::to_string(i) + "_";
    ac.AddPattern(pat);
    hay += pat;
  }
  ac.Compile();
  CHECK(ac.HasAllPatterns(hay));
  CHECK_FALSE(ac.HasAllPatterns(hay.substr(0, hay.size() - 5)));
}
