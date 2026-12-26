// SPDX-License-Identifier: MIT
// Copyright (c) 2026 AudD, LLC (https://audd.io)
//
// Turns a Source into the form fields of a request. Not part of the public API.

#ifndef AUDD_INTERNAL_SOURCE_FIELDS_HPP
#define AUDD_INTERNAL_SOURCE_FIELDS_HPP

#include <functional>

#include <audd/source.hpp>
#include "http_client.hpp"

namespace audd::internal {

// Yields fresh form fields for every attempt, so that a repeated upload never
// goes out empty.
using SourceReopener = std::function<FormFields()>;

// Throws std::invalid_argument for a std::string that is neither an HTTP(S)
// URL nor an existing file, and for a SourceFilePath that can't be opened.
SourceReopener prepare_source(const Source& source);

} // namespace audd::internal

#endif // AUDD_INTERNAL_SOURCE_FIELDS_HPP
