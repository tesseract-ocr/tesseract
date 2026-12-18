/**********************************************************************
 * File:        langconfig.h
 * Description: Validation of parameters read from a traineddata lang.config.
 *
 * (C) Copyright 2026, Google Inc.
 ** Licensed under the Apache License, Version 2.0 (the "License");
 ** you may not use this file except in compliance with the License.
 ** You may obtain a copy of the License at
 ** http://www.apache.org/licenses/LICENSE-2.0
 ** Unless required by applicable law or agreed to in writing, software
 ** distributed under the License is distributed on an "AS IS" BASIS,
 ** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 ** See the License for the specific language governing permissions and
 ** limitations under the License.
 *
 **********************************************************************/

#ifndef TESSERACT_CCMAIN_LANGCONFIG_H_
#define TESSERACT_CCMAIN_LANGCONFIG_H_

#include <cstring>
#include <string>

namespace tesseract {

// The parameters that official langdata config files (langdata and
// langdata_lstm) set. A lang.config is stored inside the traineddata, which is
// untrusted input, so only these parameters may be set from it. Parameters that
// name files or directories, or that only make sense while training, are
// denied by default. Keep the table sorted because it is searched with a
// binary search.
inline bool IsAllowedLangConfigParam(const char *name) {
  static const char *const kAllowedLangConfigParams[] = {
      "allow_blob_division",
      "assume_fixed_pitch_char_segment",
      "chop_enable",
      "classify_cp_cutoff_strength",
      "classify_integer_matcher_multiplier",
      "classify_misfit_junk_penalty",
      "disable_character_fragments",
      "edges_children_count_limit",
      "edges_children_fix",
      "edges_max_children_layers",
      "edges_max_children_per_outline",
      "edges_use_new_outline_complexity",
      "enable_new_segsearch",
      "language_model_ngram_nonmatch_score",
      "language_model_ngram_on",
      "language_model_ngram_scale_factor",
      "language_model_ngram_space_delimited_language",
      "language_model_penalty_case",
      "language_model_penalty_chartype",
      "language_model_penalty_punc",
      "language_model_use_sigmoidal_certainty",
      "merge_fragments_in_matrix",
      "ocr_devanagari_split_strategy",
      "pageseg_devanagari_split_strategy",
      "preserve_interword_spaces",
      "prioritize_division",
      "segment_nonalphabetic_script",
      "segment_penalty_dict_case_bad",
      "segment_penalty_dict_case_ok",
      "segment_penalty_dict_nonword",
      "segment_penalty_garbage",
      "segsearch_max_char_wh_ratio",
      "segsearch_max_futile_classifications",
      "stopper_nondict_certainty_base",
      "tessedit_char_blacklist",
      "tessedit_char_whitelist",
      "tessedit_fix_fuzzy_spaces",
      "tessedit_load_sublangs",
      "tessedit_ocr_engine_mode",
      "tessedit_prefer_joined_punct",
      "tessedit_tess_adaption_mode",
      "tessedit_use_primary_params_model",
      "textord_excess_blobsize",
      "textord_force_make_prop_words",
      "textord_max_noise_size",
      "textord_min_linesize",
      "textord_no_rejects",
      "textord_noise_normratio",
      "textord_noise_rejwords",
      "textord_noise_rowratio",
      "textord_noise_sizelimit",
      "textord_noise_syfract",
      "textord_occupancy_threshold",
      "textord_single_height_mode",
      "textord_space_size_is_variable",
      "textord_tabfind_aligned_gap_fraction",
      "textord_tabfind_vertical_text_ratio",
      "textord_tabvector_vertical_box_ratio",
      "textord_tabvector_vertical_gap_fraction",
      "textord_use_cjk_fp_model",
      "tosp_force_wordbreak_on_punct",
      "tosp_old_sp_kn_th_factor",
      "tosp_old_to_constrain_sp_kn",
      "tosp_old_to_method",
      "tosp_only_small_gaps_for_kern",
      "tosp_use_pre_chopping",
      "user_words_suffix",
  };
  const int count = sizeof(kAllowedLangConfigParams) / sizeof(kAllowedLangConfigParams[0]);
  int low = 0;
  int high = count - 1;
  while (low <= high) {
    const int mid = low + (high - low) / 2;
    const int cmp = strcmp(kAllowedLangConfigParams[mid], name);
    if (cmp == 0) {
      return true;
    }
    if (cmp < 0) {
      low = mid + 1;
    } else {
      high = mid - 1;
    }
  }
  return false;
}

// Returns true if token is a non-empty language code made only of ASCII
// letters, digits, underscores and hyphens. A lang.config value is untrusted,
// so it must not contain a path separator, a dot, whitespace or anything else
// that could escape the tessdata directory or change how a path is resolved.
inline bool IsSafeLangConfigLangToken(const std::string &token) {
  if (token.empty()) {
    return false;
  }
  for (const unsigned char c : token) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
          c == '_' || c == '-')) {
      return false;
    }
  }
  return true;
}

// Returns true if value is a valid tessedit_load_sublangs list. The list is
// parsed by Tesseract::ParseLanguageString as [+]*[~]?<lang>[+...]*, where
// every language code is appended to the prefix of the top-level language.
// Mirror that split here and check every code so no part of a hostile value
// can smuggle a path. An empty list is valid.
inline bool IsValidLangConfigSublangs(const std::string &value) {
  std::string remains(value);
  while (!remains.empty()) {
    size_t start = 0;
    while (start < remains.size() && remains[start] == '+') {
      ++start;
    }
    if (start < remains.size() && remains[start] == '~') {
      ++start;
    }
    size_t end = remains.find('+', start);
    if (end == std::string::npos) {
      end = remains.size();
    }
    if (!IsSafeLangConfigLangToken(remains.substr(start, end - start))) {
      return false;
    }
    remains.erase(0, end);
  }
  return true;
}

// Returns true if value can be used as user_words_suffix. Dict appends this
// value to the language data path prefix and reads the resulting file, so an
// empty value or a single safe token is allowed and anything that looks like a
// path is rejected.
inline bool IsValidLangConfigUserWordsSuffix(const std::string &value) {
  return value.empty() || IsSafeLangConfigLangToken(value);
}

} // namespace tesseract

#endif // TESSERACT_CCMAIN_LANGCONFIG_H_
