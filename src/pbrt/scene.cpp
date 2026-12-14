// Copyright 2025-2026 João Vítor Silva
// SPDX-License-Identifier: Apache-2.0

#include "pbrt/scene.h"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <string>
#include <cstring>
#include <utility>

namespace usd_pbrt {

std::string FormatNumber(double v) {
  char buffer[40];
  std::snprintf(buffer, sizeof(buffer), "%.9g", v);
  std::string text(buffer);
  // printf writes the locale's decimal point; a host may set a comma.
  const char* point = std::localeconv()->decimal_point;
  if (point && point[0] && std::string(point) != ".") {
    const size_t at = text.find(point);
    if (at != std::string::npos) text.replace(at, std::strlen(point), ".");
  }
  return text;
}

void ParamList::Add(Param param) {
  // A later declaration of the same name replaces the earlier one.
  for (Param& p : items_) {
    if (p.name == param.name) {
      p = std::move(param);
      return;
    }
  }
  items_.push_back(std::move(param));
}

const Param* ParamList::Find(std::string_view name,
                             std::initializer_list<std::string_view> types) const {
  for (const Param& p : items_) {
    if (p.name != name) continue;
    for (std::string_view t : types)
      if (p.type == t) return &p;
  }
  return nullptr;
}

const Param* ParamList::FindAny(std::string_view name) const {
  for (const Param& p : items_)
    if (p.name == name) return &p;
  return nullptr;
}

double ParamList::Float(std::string_view name, double fallback) const {
  const Param* p = Find(name, {"float", "integer"});
  return p && !p->numbers.empty() ? p->numbers[0] : fallback;
}

int ParamList::Int(std::string_view name, int fallback) const {
  const Param* p = Find(name, {"integer", "float"});
  if (!p || p->numbers.empty() || !std::isfinite(p->numbers[0]) ||
      std::fabs(p->numbers[0]) > 2e9)
    return fallback;
  return static_cast<int>(p->numbers[0]);
}

bool ParamList::Bool(std::string_view name, bool fallback) const {
  const Param* p = Find(name, {"bool"});
  return p && !p->bools.empty() ? static_cast<bool>(p->bools[0]) : fallback;
}

std::string ParamList::String(std::string_view name, const std::string& fallback) const {
  const Param* p = Find(name, {"string"});
  return p && !p->strings.empty() ? p->strings[0] : fallback;
}

const std::vector<double>* ParamList::Numbers(
    std::string_view name, std::initializer_list<std::string_view> types) const {
  const Param* p = Find(name, types);
  return p ? &p->numbers : nullptr;
}

void ParamList::MergeDefaults(const ParamList& defaults) {
  for (const Param& d : defaults.items_)
    if (!FindAny(d.name)) items_.push_back(d);
}

}  // namespace usd_pbrt
