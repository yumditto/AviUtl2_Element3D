#pragma once
// doctest が CHECK(a == b) の失敗時に shared_ptr<const BuiltShape> を文字にするための定義。
// MSVC の標準ライブラリは shared_ptr の operator<< を doctest の簡易 ostream で解決できず
// コンパイルエラーになるため、ここで文字化の方法を明示する。

#include <doctest.h>

#include <memory>
#include <string>

#include "scene3d/shape.hpp"

namespace doctest {
template <>
struct StringMaker<std::shared_ptr<const scene3d::BuiltShape>> {
    static String convert(const std::shared_ptr<const scene3d::BuiltShape>& p) {
        if (!p) return String("nullptr");
        const std::string s = "BuiltShape{key=" + p->key + ", version=" + std::to_string(p->version) + "}";
        return String(s.c_str());
    }
};
}  // namespace doctest
