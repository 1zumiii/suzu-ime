// 工具注册表：按名字创建。每移植一个工具，在这里加一行。
#include "addons/ab_question_translator.h"
#include "addons/addon_util.h"
#include "addons/autocap_filter.h"
#include "addons/calc_translator.h"
#include "addons/cn_en_spacer.h"
#include "addons/cold_word_drop.h"
#include "addons/corrector.h"
#include "addons/date_translator.h"
#include "addons/digit_sep_cn.h"
#include "addons/emoji_defer_filter.h"
#include "addons/long_word_filter.h"
#include "addons/lunar_translator.h"
#include "addons/model_badge_filter.h"
#include "addons/number_translator.h"
#include "addons/pin_cand_filter.h"
#include "addons/reduce_english_filter.h"
#include "addons/search_filter.h"
#include "addons/select_character.h"
#include "addons/unicode_translator.h"
#include "addons/uuid_translator.h"
#include "addons/v_filter.h"
#include "pipeline/stage.h"

namespace suzu::addons {

std::unique_ptr<pipeline::Filter> make_filter(std::string_view name) {
    auto [base, ns] = split_name_ns(name);
    if (base == "cold_word_drop.filter" || base == "cold_word_drop") return make_cold_word_drop_filter();
    if (base == "corrector") return make_corrector(ns.empty() ? "corrector" : ns);
    if (base == "autocap_filter") return make_autocap_filter();
    if (base == "v_filter") return make_v_filter();
    if (base == "pin_cand_filter") return make_pin_cand_filter(ns.empty() ? "pin_cand_filter" : ns);
    if (base == "cn_en_spacer") return make_cn_en_spacer();
    if (base == "model_badge_filter") return make_model_badge_filter(ns.empty() ? "model_badge_filter" : ns);
    if (base == "emoji_defer_filter") return make_emoji_defer_filter();
    if (base == "long_word_filter") return make_long_word_filter(ns.empty() ? "long_word_filter" : ns);
    if (base == "reduce_english_filter") return make_reduce_english_filter(ns.empty() ? "reduce_english_filter" : ns);
    if (base == "search") return make_search_filter(ns);
    return nullptr;
}

std::unique_ptr<pipeline::Translator> make_translator(std::string_view name) {
    auto [base, ns] = split_name_ns(name);
    if (base == "date_translator") return make_date_translator(ns.empty() ? "date_translator" : ns);
    if (base == "lunar") return make_lunar_translator(ns.empty() ? "lunar" : ns);
    if (base == "uuid") return make_uuid_translator(ns.empty() ? "uuid" : ns);
    if (base == "unicode") return make_unicode_translator();
    if (base == "number_translator") return make_number_translator();
    if (base == "calc_translator") return make_calc_translator();
    if (base == "ab_question_translator") return make_ab_question_translator();
    return nullptr;
}

std::unique_ptr<pipeline::Processor> make_processor(std::string_view name) {
    auto [base, ns] = split_name_ns(name);
    (void)ns;
    if (base == "cold_word_drop.processor" || base == "cold_word_drop") return make_cold_word_drop_processor();
    if (base == "select_character") return make_select_character();
    if (base == "digit_sep_cn") return make_digit_sep_cn();
    return nullptr;
}

}  // namespace suzu::addons
