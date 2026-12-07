#include "harness.h"

TCASE("registry unknown names") {
    CHECK(suzu::addons::make_filter("no_such_tool") == nullptr);
    CHECK(suzu::addons::make_translator("no_such_tool") == nullptr);
    CHECK(suzu::addons::make_processor("no_such_tool") == nullptr);
}
