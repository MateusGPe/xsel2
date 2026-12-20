# Patch jsoncons v1.10.0 sources fetched via CPM.
# Expected variables: jsoncons_ADDED, jsoncons_SOURCE_DIR.

# Work around infinite loop in jsoncons v1.10.0 JMESPath compiler:
# expr_state::function_expression has `default: break;` without advancing p_
# or setting an error code, hanging on unexpected bytes like `sort_by(@, &pri\xe8ce)`.
if(jsoncons_ADDED AND EXISTS "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp")
  file(READ "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" _xsel_jmespath_hpp)
  set(_xsel_jmespath_bug
"                            case ')':\n                            {\n                                push_token(token<Json>(end_function_arg), resources, output_stack, ec);\n                                if (JSONCONS_UNLIKELY(ec)) {return jmespath_expression{};}\n                                state_stack.pop_back(); \n                                ++p_;\n                                ++column_;\n                                break;\n                            }\n                            default:\n                                break;")
  set(_xsel_jmespath_fix
"                            case ')':\n                            {\n                                push_token(token<Json>(end_function_arg), resources, output_stack, ec);\n                                if (JSONCONS_UNLIKELY(ec)) {return jmespath_expression{};}\n                                state_stack.pop_back(); \n                                ++p_;\n                                ++column_;\n                                break;\n                            }\n                            default:\n                                ec = jmespath_errc::syntax_error;\n                                return jmespath_expression{};")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_bug}" _xsel_jmespath_pos)
  if(NOT _xsel_jmespath_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_bug}" "${_xsel_jmespath_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp to avoid infinite loop in expr_state::function_expression")
  endif()

  # Work around heap-buffer-overflow in jsoncons v1.10.0 JMESPath compiler:
  # expr_state::rhs_expression pops state_stack on unmatched ')' without checking
  # if the stack has a parent frame, causing state_stack.back() on an empty vector.
  set(_xsel_jmespath_rparen_bug
"                            case ')':\n                            {\n                                state_stack.pop_back();\n                                break;\n                            }")
  set(_xsel_jmespath_rparen_fix
"                            case ')':\n                            {\n                                if (state_stack.size() <= 1)\n                                {\n                                    ec = jmespath_errc::syntax_error;\n                                    return jmespath_expression{};\n                                }\n                                state_stack.pop_back();\n                                break;\n                            }")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_rparen_bug}" _xsel_jmespath_rparen_pos)
  if(NOT _xsel_jmespath_rparen_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_rparen_bug}" "${_xsel_jmespath_rparen_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp to reject unmatched ')' in expr_state::rhs_expression")
  endif()

  # Work around infinite loop in jsoncons v1.10.0 JMESPath compiler:
  # expr_state::multi_select_hash hits `break;` on '*', ']', '?', ':', '-', or
  # digits without advancing p_ or setting an error code, hanging on inputs like `{5]`.
  set(_xsel_jmespath_msh_bug
"                    case expr_state::multi_select_hash:\n                        switch(*p_)\n                        {\n                            case '*':\n                            case ']':\n                            case '?':\n                            case ':':\n                            case '-':case '0':case '1':case '2':case '3':case '4':case '5':case '6':case '7':case '8':case '9':\n                                break;")
  set(_xsel_jmespath_msh_fix
"                    case expr_state::multi_select_hash:\n                        switch(*p_)\n                        {\n                            case '*':\n                            case ']':\n                            case '?':\n                            case ':':\n                            case '-':case '0':case '1':case '2':case '3':case '4':case '5':case '6':case '7':case '8':case '9':\n                                ec = jmespath_errc::expected_key;\n                                return jmespath_expression{};")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_msh_bug}" _xsel_jmespath_msh_pos)
  if(NOT _xsel_jmespath_msh_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_msh_bug}" "${_xsel_jmespath_msh_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp to avoid infinite loop in expr_state::multi_select_hash")
  endif()

  # Work around implicit signed-to-unsigned conversion in MyHash when custom
  # function names contain characters below 'a' (e.g. '_' or uppercase).
  set(_xsel_jmespath_hash_bug
"                    for (char_type c : s) {\n                        hash_value = (hash_value + (c - 'a' + 1) * p_pow) % m;\n                        p_pow = (p_pow * p) % m;\n                    }")
  set(_xsel_jmespath_hash_fix
"                    for (char_type c : s) {\n                        const std::uintmax_t uc = static_cast<std::make_unsigned_t<char_type>>(c);\n                        hash_value = (hash_value + uc * p_pow) % static_cast<std::uintmax_t>(m);\n                        p_pow = (p_pow * static_cast<std::uintmax_t>(p)) % static_cast<std::uintmax_t>(m);\n                    }")
  string(FIND "${_xsel_jmespath_hpp}" "${_xsel_jmespath_hash_bug}" _xsel_jmespath_hash_pos)
  if(NOT _xsel_jmespath_hash_pos EQUAL -1)
    string(REPLACE "${_xsel_jmespath_hash_bug}" "${_xsel_jmespath_hash_fix}" _xsel_jmespath_hpp "${_xsel_jmespath_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jmespath/jmespath.hpp" "${_xsel_jmespath_hpp}")
    message(STATUS "Patched jsoncons jmespath.hpp MyHash to avoid implicit sign change")
  endif()
endif()

# Work around signed integer overflow, division by zero, and INT64_MIN UB in
# jsoncons v1.10.0 JSONPath arithmetic operators (unary minus, +, -, *, /, %).
if(jsoncons_ADDED AND EXISTS "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jsonpath/token_evaluator.hpp")
  file(READ "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jsonpath/token_evaluator.hpp" _xsel_jp_eval_hpp)
  set(_xsel_jp_eval_modified FALSE)

  set(_xsel_jp_neg_bug
"            if (val.is_int64())\n            {\n                return Json(-val.template as<int64_t>(), semantic_tag::none);\n            }")
  set(_xsel_jp_neg_fix
"            if (val.is_int64())\n            {\n                const int64_t v = val.template as<int64_t>();\n                if (v == INT64_MIN)\n                {\n                    return Json(static_cast<double>(v) * -1.0, semantic_tag::none);\n                }\n                return Json(-v, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_neg_bug}" _xsel_jp_neg_pos)
  if(NOT _xsel_jp_neg_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_neg_bug}" "${_xsel_jp_neg_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard unary_minus_operator against INT64_MIN overflow")
  endif()

  set(_xsel_jp_add_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() + rhs.template as<int64_t>())), semantic_tag::none);\n            }")
  set(_xsel_jp_add_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if ((r > 0 && l > INT64_MAX - r) || (r < 0 && l < INT64_MIN - r))\n                {\n                    return Json(static_cast<double>(l) + static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l + r, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_add_bug}" _xsel_jp_add_pos)
  if(NOT _xsel_jp_add_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_add_bug}" "${_xsel_jp_add_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard plus_operator against signed overflow")
  endif()

  set(_xsel_jp_sub_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() - rhs.template as<int64_t>())), semantic_tag::none);\n            }")
  set(_xsel_jp_sub_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if ((r < 0 && l > INT64_MAX + r) || (r > 0 && l < INT64_MIN + r))\n                {\n                    return Json(static_cast<double>(l) - static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l - r, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_sub_bug}" _xsel_jp_sub_pos)
  if(NOT _xsel_jp_sub_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_sub_bug}" "${_xsel_jp_sub_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard minus_operator against signed overflow")
  endif()

  set(_xsel_jp_mul_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() * rhs.template as<int64_t>())), semantic_tag::none);\n            }")
  set(_xsel_jp_mul_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                const bool overflow =\n                    (l > 0 && r > 0 && l > INT64_MAX / r) ||\n                    (l > 0 && r < 0 && r < INT64_MIN / l) ||\n                    (l < 0 && r > 0 && l < INT64_MIN / r) ||\n                    (l < 0 && r < 0 && l < INT64_MAX / r);\n                if (overflow)\n                {\n                    return Json(static_cast<double>(l) * static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l * r, semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_mul_bug}" _xsel_jp_mul_pos)
  if(NOT _xsel_jp_mul_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_mul_bug}" "${_xsel_jp_mul_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard mult_operator against signed overflow")
  endif()

  set(_xsel_jp_div_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() / rhs.template as<int64_t>())), semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                return Json((lhs.template as<uint64_t>() / rhs.template as<uint64_t>()), semantic_tag::none);\n            }")
  set(_xsel_jp_div_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                if (l == INT64_MIN && r == -1)\n                {\n                    return Json(static_cast<double>(l) / static_cast<double>(r), semantic_tag::none);\n                }\n                return Json(l / r, semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                const uint64_t r = rhs.template as<uint64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                return Json((lhs.template as<uint64_t>() / r), semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_div_bug}" _xsel_jp_div_pos)
  if(NOT _xsel_jp_div_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_div_bug}" "${_xsel_jp_div_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard div_operator against zero/overflow")
  endif()

  set(_xsel_jp_mod_bug
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                return Json(((lhs.template as<int64_t>() % rhs.template as<int64_t>())), semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                return Json((lhs.template as<uint64_t>() % rhs.template as<uint64_t>()), semantic_tag::none);\n            }")
  set(_xsel_jp_mod_fix
"            if (lhs.is_int64() && rhs.is_int64())\n            {\n                const int64_t l = lhs.template as<int64_t>();\n                const int64_t r = rhs.template as<int64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                if (l == INT64_MIN && r == -1)\n                {\n                    return Json(int64_t(0), semantic_tag::none);\n                }\n                return Json(l % r, semantic_tag::none);\n            }\n            if (lhs.is_uint64() && rhs.is_uint64())\n            {\n                const uint64_t r = rhs.template as<uint64_t>();\n                if (r == 0)\n                {\n                    return Json::null();\n                }\n                return Json((lhs.template as<uint64_t>() % r), semantic_tag::none);\n            }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_mod_bug}" _xsel_jp_mod_pos)
  if(NOT _xsel_jp_mod_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_mod_bug}" "${_xsel_jp_mod_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp to guard modulus_operator against zero/overflow")
  endif()

  # Work around implicit signed-to-unsigned conversion in MyHash when custom
  # function names contain characters below 'a' (e.g. '_' or uppercase).
  set(_xsel_jp_hash_bug
"                for (char_type c : s) {\n                    hash_value = (hash_value + (c - 'a' + 1) * p_pow) % m;\n                    p_pow = (p_pow * p) % m;\n                }")
  set(_xsel_jp_hash_fix
"                for (char_type c : s) {\n                    const std::uintmax_t uc = static_cast<std::make_unsigned_t<char_type>>(c);\n                    hash_value = (hash_value + uc * p_pow) % static_cast<std::uintmax_t>(m);\n                    p_pow = (p_pow * static_cast<std::uintmax_t>(p)) % static_cast<std::uintmax_t>(m);\n                }")
  string(FIND "${_xsel_jp_eval_hpp}" "${_xsel_jp_hash_bug}" _xsel_jp_hash_pos)
  if(NOT _xsel_jp_hash_pos EQUAL -1)
    string(REPLACE "${_xsel_jp_hash_bug}" "${_xsel_jp_hash_fix}" _xsel_jp_eval_hpp "${_xsel_jp_eval_hpp}")
    set(_xsel_jp_eval_modified TRUE)
    message(STATUS "Patched jsoncons token_evaluator.hpp MyHash to avoid implicit sign change")
  endif()

  if(_xsel_jp_eval_modified)
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons_ext/jsonpath/token_evaluator.hpp" "${_xsel_jp_eval_hpp}")
  endif()
endif()

# Work around Clang -std=c++20 build error in jsoncons more_type_traits.hpp:
# std::is_integral<unsigned __int128>::value is false under strict ISO mode,
# selecting the fallback specialization whose 2-arg constructor is ill-formed
# for the scalar `unsigned __int128` type.
if(jsoncons_ADDED AND EXISTS "${jsoncons_SOURCE_DIR}/include/jsoncons/utility/more_type_traits.hpp")
  file(READ "${jsoncons_SOURCE_DIR}/include/jsoncons/utility/more_type_traits.hpp" _xsel_mtt_hpp)
  set(_xsel_mtt_bug
"        static constexpr T(max)() noexcept\n        {\n            return T((std::numeric_limits<uint64_t>::max)(), (std::numeric_limits<uint64_t>::max)());\n        }")
  set(_xsel_mtt_fix
"        static constexpr T(max)() noexcept\n        {\n            if constexpr (!std::is_class<T>::value)\n                return ~static_cast<T>(0);\n            else\n                return T((std::numeric_limits<uint64_t>::max)(), (std::numeric_limits<uint64_t>::max)());\n        }")
  string(FIND "${_xsel_mtt_hpp}" "${_xsel_mtt_bug}" _xsel_mtt_pos)
  if(NOT _xsel_mtt_pos EQUAL -1)
    string(REPLACE "${_xsel_mtt_bug}" "${_xsel_mtt_fix}" _xsel_mtt_hpp "${_xsel_mtt_hpp}")
    file(WRITE "${jsoncons_SOURCE_DIR}/include/jsoncons/utility/more_type_traits.hpp" "${_xsel_mtt_hpp}")
    message(STATUS "Patched jsoncons more_type_traits.hpp for scalar uint128 max() under strict ISO C++")
  endif()
endif()
