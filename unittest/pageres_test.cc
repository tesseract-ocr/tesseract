// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "pageres.h"

#include <tesseract/pageiterator.h>
#include "boxword.h"
#include "ocrblock.h"
#include "ocrpara.h"
#include "ocrrow.h"
#include "rect.h"
#include "stepblob.h"
#include "unicharset.h"
#include "werd.h"

#include "include_gunit.h"

#include <set>
#include <vector>

namespace tesseract {

namespace {

// Makes a word of rectangular blobs, one per box.
WERD *MakeWord(const std::vector<TBOX> &boxes) {
  C_BLOB_LIST blobs;
  C_BLOB_IT b_it(&blobs);
  for (const auto &box : boxes) {
    b_it.add_after_then_move(C_BLOB::FakeBlob(box));
  }
  return new WERD(&blobs, 1, nullptr);
}

// Adds a block with one row per element of rows. Without rows it is empty.
BLOCK *AddBlock(BLOCK_LIST *blocks,
                const std::vector<std::vector<WERD *>> &rows) {
  auto *block = new BLOCK("", true, 0, 0, 0, 0, 200, 50);
  ROW_IT row_it(block->row_list());
  for (const auto &words : rows) {
    int32_t xstarts[] = {0, 200};
    double coeffs[] = {0.0, 0.0, 10.0};
    auto *row = new ROW(1, xstarts, coeffs, 20.0f, 10.0f, -5.0f, 0, 10);
    WERD_IT w_it(row->word_list());
    for (auto *word : words) {
      w_it.add_to_end(word);
    }
    row->recalc_bounding_box();
    row_it.add_to_end(row);
  }
  BLOCK_IT block_it(blocks);
  block_it.add_to_end(block);
  return block;
}

// Returns an iterator at the word made from werd.
PAGE_RES_IT PageResItAt(PAGE_RES *page_res, const WERD *werd) {
  PAGE_RES_IT it(page_res);
  while (it.word()->word != werd) {
    it.forward();
  }
  return it;
}

// Returns an iterator at the first empty block.
PAGE_RES_IT PageResItAtEmptyBlock(PAGE_RES *page_res) {
  PAGE_RES_IT it(page_res);
  it.restart_page_with_empties();
  while (it.word() != nullptr) {
    it.forward_with_empties();
  }
  return it;
}

// Adds a block to blocks, with one row holding the given words.
void AddRow(BLOCK_LIST *blocks, const std::vector<WERD *> &words) {
  AddBlock(blocks, {words});
}

// Makes a word as the LSTM recognizer gives it: a combination that owns a
// word with one fake blob per character.
WERD_RES *MakeLSTMWord(const std::vector<TBOX> &boxes,
                       const UNICHARSET &unicharset) {
  auto *word_res = new WERD_RES(MakeWord(boxes));
  word_res->combination = true;
  word_res->SetupFake(unicharset);
  return word_res;
}

// Makes the word a language gives back when its LSTM recognizer finds no
// words: its copy of the input word (WordData::lang_words), with the fake
// result of WERD_RES::SetupFake.
WERD_RES *MakeWholeWord(const WERD_RES &input, const UNICHARSET &unicharset) {
  auto *word_res = new WERD_RES;
  word_res->InitForRetryRecognition(input);
  word_res->SetupFake(unicharset);
  return word_res;
}

// Makes the word a language gives back when its legacy engine recognized the
// input word: its copy of the input word, with a box for each character and
// a best_state which counts the pieces that the blobs were chopped into.
// Unlike a fake result, it is not necessarily done.
WERD_RES *MakeLegacyWord(const WERD_RES &input, const UNICHARSET &unicharset,
                         const std::vector<TBOX> &char_boxes,
                         const std::vector<int> &best_state) {
  WERD_RES *word_res = MakeWholeWord(input, unicharset);
  delete word_res->box_word;
  word_res->box_word = new BoxWord;
  for (const auto &box : char_boxes) {
    word_res->box_word->InsertBox(word_res->box_word->length(), box);
  }
  word_res->best_state = best_state;
  word_res->done = false;
  return word_res;
}

// Checks that each word of the row has one owner: a combination owns its
// word, any other word is on the row's word list once, and no two words of
// the row share a WERD.
void ExpectEachWordOwnedOnce(ROW_RES *row_res) {
  WERD_LIST *row_words = row_res->row->word_list();
  std::set<const WERD *> seen;
  int non_combinations = 0;
  WERD_RES_IT wr_it(&row_res->word_res_list);
  for (wr_it.mark_cycle_pt(); !wr_it.cycled_list(); wr_it.forward()) {
    const WERD_RES *word_res = wr_it.data();
    EXPECT_TRUE(seen.insert(word_res->word).second);
    int on_row = 0;
    WERD_IT w_it(row_words);
    for (w_it.mark_cycle_pt(); !w_it.cycled_list(); w_it.forward()) {
      if (w_it.data() == word_res->word) {
        ++on_row;
      }
    }
    if (word_res->combination) {
      EXPECT_EQ(0, on_row);
    } else {
      EXPECT_EQ(1, on_row);
      ++non_combinations;
    }
  }
  EXPECT_EQ(non_combinations, row_words->length());
}

const std::vector<TBOX> kInputBlobs = {
    TBOX(10, 10, 20, 30), TBOX(25, 10, 35, 30), TBOX(40, 10, 50, 30)};

// With several languages, classify_word_and_language can replace a word
// with LSTM words of one language mixed with the whole input word of
// another, which shares the input WERD. ReplaceCurrentWord must not link
// that WERD into the row a second time and then delete it.
TEST(PageResTest, ReplaceCurrentWordCopiesSharedInputWord) {
  UNICHARSET unicharset;
  BLOCK_LIST blocks;
  WERD *input_werd = MakeWord(kInputBlobs);
  input_werd->set_flag(W_BOL, true);
  input_werd->set_flag(W_EOL, true);
  AddRow(&blocks, {input_werd});
  PAGE_RES page_res(false, &blocks, nullptr);
  PAGE_RES_IT it(&page_res);
  ASSERT_EQ(input_werd, it.word()->word);

  WERD_RES *whole = MakeWholeWord(*it.word(), unicharset);
  WERD_RES *lstm = MakeLSTMWord({TBOX(60, 10, 70, 30)}, unicharset);
  PointerVector<WERD_RES> words;
  words.push_back(whole);
  words.push_back(lstm);
  it.ReplaceCurrentWord(&words);

  // The input WERD is deleted, so no replacement may still use it. Only the
  // pointer values are compared, so this fails cleanly without the fix.
  ASSERT_NE(input_werd, whole->word);
  ExpectEachWordOwnedOnce(it.row());
  EXPECT_FALSE(whole->combination);
  EXPECT_FALSE(lstm->combination);
  // The whole word gets the input blobs back, one per character.
  EXPECT_EQ(3, whole->word->cblob_list()->length());
  EXPECT_EQ(3u, whole->box_word->length());
  EXPECT_EQ(TBOX(10, 10, 50, 30), whole->word->bounding_box());
  EXPECT_TRUE(whole->word->flag(W_BOL));
  EXPECT_FALSE(whole->word->flag(W_EOL));
  EXPECT_FALSE(lstm->word->flag(W_BOL));
  EXPECT_TRUE(lstm->word->flag(W_EOL));

  it.restart_page();
  EXPECT_EQ(whole, it.word());
  EXPECT_EQ(lstm, it.forward());
  EXPECT_EQ(nullptr, it.forward());
}

// The same, with an input word that is a combination of fuzzy-spaced words
// (made by ROW_RES), which owns its WERD and deletes it with itself.
TEST(PageResTest, ReplaceCurrentWordCopiesSharedCombinationWord) {
  UNICHARSET unicharset;
  BLOCK_LIST blocks;
  WERD *first = MakeWord({kInputBlobs[0], kInputBlobs[1]});
  WERD *second = MakeWord({kInputBlobs[2]});
  second->set_flag(W_FUZZY_NON, true);
  AddRow(&blocks, {first, second});
  PAGE_RES page_res(false, &blocks, nullptr);
  PAGE_RES_IT it(&page_res);
  ASSERT_TRUE(it.word()->combination);
  const WERD *input_werd = it.word()->word;

  WERD_RES *whole = MakeWholeWord(*it.word(), unicharset);
  WERD_RES *lstm = MakeLSTMWord({TBOX(60, 10, 70, 30)}, unicharset);
  PointerVector<WERD_RES> words;
  words.push_back(whole);
  words.push_back(lstm);
  it.ReplaceCurrentWord(&words);

  // The input WERD is deleted, so no replacement may still use it.
  ASSERT_NE(input_werd, whole->word);
  ExpectEachWordOwnedOnce(it.row());
  EXPECT_TRUE(whole->combination);
  EXPECT_TRUE(lstm->combination);
  EXPECT_EQ(3, whole->word->cblob_list()->length());
  EXPECT_EQ(TBOX(10, 10, 50, 30), whole->word->bounding_box());
  // The words of the fuzzy-spaced combination stay on the row.
  EXPECT_EQ(2, it.row()->row->word_list()->length());

  it.restart_page();
  EXPECT_EQ(whole, it.word());
  EXPECT_EQ(lstm, it.forward());
  EXPECT_EQ(nullptr, it.forward());
}

// Makes a row whose input word is a combination of two fuzzy-spaced words,
// as ROW_RES makes for a line of Arabic script with uncertain spaces, and
// replaces that word with LSTM words of the given boxes, one box per
// character. Returns the LSTM words, which the page owns afterwards.
std::vector<WERD_RES *> ReplaceCombination(
    BLOCK_LIST *blocks, const std::vector<TBOX> &first,
    const std::vector<TBOX> &second, const std::vector<std::vector<TBOX>> &lstm,
    PAGE_RES **page_res) {
  static const UNICHARSET unicharset;
  WERD *second_werd = MakeWord(second);
  second_werd->set_flag(W_FUZZY_NON, true);
  AddRow(blocks, {MakeWord(first), second_werd});
  *page_res = new PAGE_RES(false, blocks, nullptr);
  PAGE_RES_IT it(*page_res);
  EXPECT_TRUE(it.word()->combination);
  PointerVector<WERD_RES> words;
  std::vector<WERD_RES *> result;
  for (const auto &boxes : lstm) {
    WERD_RES *word = MakeLSTMWord(boxes, unicharset);
    words.push_back(word);
    result.push_back(word);
  }
  it.ReplaceCurrentWord(&words);
  return result;
}

// Returns whether the word holds a blob with exactly this box, which is true
// for an input blob that was not clipped.
bool HasBlob(const WERD_RES *word, const TBOX &box) {
  C_BLOB_IT b_it(word->word->cblob_list());
  for (b_it.mark_cycle_pt(); !b_it.cycled_list(); b_it.forward()) {
    if (b_it.data()->bounding_box() == box) {
      return true;
    }
  }
  return false;
}

const std::vector<TBOX> kLongWord = {TBOX(10, 10, 20, 30), TBOX(25, 10, 35, 30),
                                     TBOX(40, 10, 50, 30), TBOX(55, 10, 65, 30),
                                     TBOX(70, 10, 80, 30)};
// The second part of each combination, far right of the first.
const std::vector<TBOX> kFarWord = {TBOX(250, 10, 260, 30)};

// One part of the input word covers a long and a short LSTM word. The short
// word is too small for a significant overlap with that part, so the long
// word must not take its blobs. A dot right of the middle of the gap between
// the two words goes to the short word and stays a real blob.
TEST(PageResTest, ReplaceCurrentWordKeepsShortNextWordBlobs) {
  BLOCK_LIST blocks;
  PAGE_RES *page_res;
  const TBOX dot(91, 10, 97, 30);
  const TBOX short_blob(100, 10, 118, 30);
  std::vector<TBOX> first = kLongWord;
  first.push_back(dot);
  first.push_back(short_blob);
  auto words = ReplaceCombination(
      &blocks, first, kFarWord, {kLongWord, {short_blob}, kFarWord}, &page_res);
  EXPECT_EQ(TBOX(10, 10, 80, 30), words[0]->word->bounding_box());
  EXPECT_EQ(5, words[0]->word->cblob_list()->length());
  EXPECT_EQ(TBOX(91, 10, 118, 30), words[1]->word->bounding_box());
  EXPECT_TRUE(HasBlob(words[1], dot));
  EXPECT_TRUE(HasBlob(words[1], short_blob));
  EXPECT_EQ(TBOX(250, 10, 260, 30), words[2]->word->bounding_box());
  delete page_res;
}

// The same with LSTM word boxes which overlap. The long word keeps the blobs
// inside its own LSTM box.
TEST(PageResTest, ReplaceCurrentWordKeepsBlobsInsideOwnLSTMBox) {
  BLOCK_LIST blocks;
  PAGE_RES *page_res;
  const TBOX last_blob(72, 10, 80, 30);
  const TBOX short_blob(84, 10, 95, 30);
  std::vector<TBOX> long_word(kLongWord.begin(), kLongWord.end() - 1);
  long_word.push_back(last_blob);
  std::vector<TBOX> first = long_word;
  first.push_back(short_blob);
  auto words = ReplaceCombination(&blocks, first, kFarWord,
                                  {long_word, {TBOX(76, 10, 95, 30)}, kFarWord},
                                  &page_res);
  EXPECT_EQ(TBOX(10, 10, 80, 30), words[0]->word->bounding_box());
  EXPECT_TRUE(HasBlob(words[0], last_blob));
  EXPECT_EQ(TBOX(84, 10, 95, 30), words[1]->word->bounding_box());
  EXPECT_TRUE(HasBlob(words[1], short_blob));
  delete page_res;
}

// A long, a short and a long LSTM word in one part of the input word. A blob
// which the short word leaves over goes to the next word, whose box must not
// reach back over the short word.
TEST(PageResTest, ReplaceCurrentWordKeepsNextWordOffShortWord) {
  BLOCK_LIST blocks;
  PAGE_RES *page_res;
  const TBOX short_blob(100, 10, 116, 30);
  const TBOX left_over(112, 10, 124, 30);
  const std::vector<TBOX> third = {
      TBOX(140, 10, 160, 30), TBOX(165, 10, 185, 30), TBOX(190, 10, 210, 30)};
  std::vector<TBOX> first = kLongWord;
  first.push_back(short_blob);
  first.push_back(left_over);
  first.insert(first.end(), third.begin(), third.end());
  auto words = ReplaceCombination(
      &blocks, first, kFarWord,
      {kLongWord, {TBOX(100, 10, 118, 30)}, third, kFarWord}, &page_res);
  EXPECT_EQ(TBOX(10, 10, 80, 30), words[0]->word->bounding_box());
  EXPECT_EQ(TBOX(100, 10, 116, 30), words[1]->word->bounding_box());
  EXPECT_LE(words[1]->word->bounding_box().right(),
            words[2]->word->bounding_box().left());
  EXPECT_EQ(210, words[2]->word->bounding_box().right());
  EXPECT_TRUE(HasBlob(words[2], third[0]));
  delete page_res;
}

// restart_row() starts from the current block, so use a block after the first.
TEST(PageResTest, RestartRowInLaterBlock) {
  BLOCK_LIST blocks;
  WERD *a1 = MakeWord({kInputBlobs[0]});
  WERD *b1 = MakeWord({kInputBlobs[0]});
  WERD *b2 = MakeWord({kInputBlobs[1]});
  WERD *b3 = MakeWord({kInputBlobs[0]});
  WERD *b4 = MakeWord({kInputBlobs[1]});
  WERD *c1 = MakeWord({kInputBlobs[0]});
  AddBlock(&blocks, {{a1}});
  AddBlock(&blocks, {{b1, b2}, {b3, b4}});
  AddBlock(&blocks, {{c1}});
  PAGE_RES page_res(false, &blocks, nullptr);
  PAGE_RES_IT it(&page_res);
  while (it.word()->word != b2) {
    it.forward();
  }
  EXPECT_EQ(b1, it.restart_row()->word);
  EXPECT_EQ(b2, it.forward()->word);
  EXPECT_EQ(b3, it.forward()->word);
  EXPECT_EQ(b4, it.forward()->word);
  ROW_RES *row = it.row();
  EXPECT_EQ(b3, it.restart_row()->word);
  EXPECT_EQ(row, it.row());
  EXPECT_EQ(b4, it.forward()->word);
  EXPECT_EQ(c1, it.forward()->word);
  EXPECT_EQ(nullptr, it.forward());
}

TEST(PageResTest, StartBlockWithEmptyBlock) {
  BLOCK_LIST blocks;
  WERD *a1 = MakeWord({kInputBlobs[0]});
  WERD *b1 = MakeWord({kInputBlobs[0]});
  WERD *b2 = MakeWord({kInputBlobs[1]});
  AddBlock(&blocks, {{a1}});
  AddBlock(&blocks, {});
  AddBlock(&blocks, {{b1}, {b2}});
  PAGE_RES page_res(false, &blocks, nullptr);
  PAGE_RES_IT it(&page_res);
  it.restart_page_with_empties();
  EXPECT_EQ(a1, it.word()->word);

  EXPECT_EQ(nullptr, it.forward_with_empties());
  BLOCK_RES *empty_block = it.block();
  ASSERT_NE(nullptr, empty_block);
  EXPECT_EQ(nullptr, it.start_block(true));
  EXPECT_EQ(empty_block, it.block());

  EXPECT_EQ(b1, it.forward_with_empties()->word);
  EXPECT_EQ(b2, it.forward_with_empties()->word);
  BLOCK_RES *block = it.block();
  EXPECT_EQ(b1, it.start_block(true)->word);
  EXPECT_EQ(block, it.block());
  // As at the start of the page, there is no previous word.
  EXPECT_EQ(nullptr, it.prev_block());
  EXPECT_EQ(nullptr, it.prev_word());
  EXPECT_EQ(b2, it.forward_with_empties()->word);
  EXPECT_EQ(nullptr, it.forward_with_empties());
  EXPECT_EQ(nullptr, it.block());
}

// RestartParagraph() starts from the current block, so use a block after the
// first.
TEST(PageIteratorTest, RestartParagraphInLaterBlock) {
  BLOCK_LIST blocks;
  WERD *a1 = MakeWord({kInputBlobs[0]});
  WERD *b1 = MakeWord({kInputBlobs[0]});
  WERD *b2 = MakeWord({kInputBlobs[0]});
  WERD *b3 = MakeWord({kInputBlobs[0]});
  WERD *b4 = MakeWord({kInputBlobs[1]});
  AddBlock(&blocks, {{a1}});
  BLOCK *block = AddBlock(&blocks, {{b1}, {b2}, {b3, b4}});
  auto *first = new PARA;
  auto *second = new PARA;
  PARA_IT para_it(block->para_list());
  para_it.add_to_end(first);
  para_it.add_to_end(second);
  ROW_IT row_it(block->row_list());
  row_it.data()->set_para(first);
  row_it.forward();
  row_it.data()->set_para(second);
  row_it.forward();
  row_it.data()->set_para(second);
  PAGE_RES page_res(false, &blocks, nullptr);
  // The Tesseract object is only needed for images.
  PageIterator it(&page_res, nullptr, 1, 300, 0, 0, 200, 50);
  PAGE_RES_IT b4_it = PageResItAt(&page_res, b4);
  while (!it.PositionedAtSameWord(&b4_it)) {
    ASSERT_TRUE(it.Next(RIL_WORD));
  }

  it.RestartParagraph();
  PAGE_RES_IT b2_it = PageResItAt(&page_res, b2);
  EXPECT_TRUE(it.PositionedAtSameWord(&b2_it));
  EXPECT_TRUE(it.IsAtBeginningOf(RIL_PARA));
  ASSERT_TRUE(it.Next(RIL_WORD));
  PAGE_RES_IT b3_it = PageResItAt(&page_res, b3);
  EXPECT_TRUE(it.PositionedAtSameWord(&b3_it));
}

// RestartParagraph() used to leave a look-ahead that skipped an empty block
// after a block with a single word.
TEST(PageIteratorTest, NextAfterRestartParagraphVisitsEmptyBlock) {
  BLOCK_LIST blocks;
  WERD *a1 = MakeWord({kInputBlobs[0]});
  WERD *b1 = MakeWord({kInputBlobs[0]});
  AddBlock(&blocks, {{a1}});
  AddBlock(&blocks, {});
  AddBlock(&blocks, {{b1}});
  PAGE_RES page_res(false, &blocks, nullptr);
  PageIterator it(&page_res, nullptr, 1, 300, 0, 0, 200, 50);
  PAGE_RES_IT a1_it = PageResItAt(&page_res, a1);
  ASSERT_TRUE(it.PositionedAtSameWord(&a1_it));

  it.RestartParagraph();
  ASSERT_TRUE(it.Next(RIL_WORD));
  PAGE_RES_IT empty_it = PageResItAtEmptyBlock(&page_res);
  EXPECT_TRUE(it.PositionedAtSameWord(&empty_it));
}

// The same for RestartRow() on a single-word last row of a block.
TEST(PageIteratorTest, NextAfterRestartRowVisitsEmptyBlock) {
  BLOCK_LIST blocks;
  WERD *a1 = MakeWord({kInputBlobs[0]});
  WERD *a2 = MakeWord({kInputBlobs[0]});
  WERD *b1 = MakeWord({kInputBlobs[0]});
  AddBlock(&blocks, {{a1}, {a2}});
  AddBlock(&blocks, {});
  AddBlock(&blocks, {{b1}});
  PAGE_RES page_res(false, &blocks, nullptr);
  PageIterator it(&page_res, nullptr, 1, 300, 0, 0, 200, 50);
  ASSERT_TRUE(it.Next(RIL_WORD));
  PAGE_RES_IT a2_it = PageResItAt(&page_res, a2);
  ASSERT_TRUE(it.PositionedAtSameWord(&a2_it));

  it.RestartRow();
  EXPECT_TRUE(it.PositionedAtSameWord(&a2_it));
  ASSERT_TRUE(it.Next(RIL_WORD));
  PAGE_RES_IT empty_it = PageResItAtEmptyBlock(&page_res);
  EXPECT_TRUE(it.PositionedAtSameWord(&empty_it));
}

// Adds a rejected blob (noise or a diacritic) to a word.
void AddRejectedBlob(WERD *word, const TBOX &box) {
  C_BLOB_IT it(word->rej_cblob_list());
  it.add_to_end(C_BLOB::FakeBlob(box));
}

// The rows of AddBlock have the baseline at y = 10 and a line height of 35
// (x-height 20, ascenders 10, descenders -5). With an LSTM model the words of
// a row are recognized together as a line, unless a word is taller than 1.25
// times the line height (43.75) or follows a gap wider than twice the line
// height (70). A word which is added to the line has the flag W_FUZZY_NON.

// A rejected blob far below a word (noise between the text lines, a
// diacritic of the next line) must not make the word look too tall: it would
// be cut off from the line and recognized alone, which splits a word of the
// text if the words of the row are not the words of the text.
TEST(RowResTest, RejectedBlobDoesNotSplitLine) {
  BLOCK_LIST blocks;
  WERD *first = MakeWord({TBOX(10, 10, 30, 40)});
  WERD *second = MakeWord({TBOX(40, 10, 60, 40)});
  AddRejectedBlob(second, TBOX(45, -25, 48, -20));
  WERD *third = MakeWord({TBOX(70, 10, 90, 40)});
  AddRow(&blocks, {first, second, third});
  EXPECT_EQ(second->bounding_box().height(), 65);
  PAGE_RES page_res(true, &blocks, nullptr);
  EXPECT_TRUE(second->flag(W_FUZZY_NON));
  EXPECT_TRUE(third->flag(W_FUZZY_NON));
}

// The same for the first word of the line.
TEST(RowResTest, RejectedBlobOfFirstWordDoesNotSplitLine) {
  BLOCK_LIST blocks;
  WERD *first = MakeWord({TBOX(10, 10, 30, 40)});
  AddRejectedBlob(first, TBOX(15, 70, 18, 75));
  WERD *second = MakeWord({TBOX(40, 10, 60, 40)});
  AddRow(&blocks, {first, second});
  PAGE_RES page_res(true, &blocks, nullptr);
  EXPECT_TRUE(second->flag(W_FUZZY_NON));
}

// A rejected blob in a wide gap does not join the words on both sides.
TEST(RowResTest, RejectedBlobDoesNotBridgeGap) {
  BLOCK_LIST blocks;
  WERD *first = MakeWord({TBOX(10, 10, 30, 40)});
  AddRejectedBlob(first, TBOX(95, 20, 98, 23));
  WERD *second = MakeWord({TBOX(105, 10, 125, 40)});
  AddRow(&blocks, {first, second});
  PAGE_RES page_res(true, &blocks, nullptr);
  EXPECT_FALSE(second->flag(W_FUZZY_NON));
}

// A word whose good blobs are too tall still stays alone.
TEST(RowResTest, TallWordStaysAlone) {
  BLOCK_LIST blocks;
  WERD *first = MakeWord({TBOX(10, 10, 30, 40)});
  WERD *second = MakeWord({TBOX(40, 10, 60, 70)});
  AddRow(&blocks, {first, second});
  PAGE_RES page_res(true, &blocks, nullptr);
  EXPECT_FALSE(second->flag(W_FUZZY_NON));
}

// A word which has only rejected blobs is measured with these.
TEST(RowResTest, WordOfRejectedBlobsKeepsItsBox) {
  BLOCK_LIST blocks;
  WERD *first = MakeWord({TBOX(10, 10, 30, 40)});
  WERD *second = MakeWord({});
  AddRejectedBlob(second, TBOX(40, 10, 60, 70));
  AddRow(&blocks, {first, second});
  PAGE_RES page_res(true, &blocks, nullptr);
  EXPECT_FALSE(second->flag(W_FUZZY_NON));
}

// A word of repeated characters (a leader) is recognized alone. It must not
// be added to the word before it, and the word after it must not be added to
// it: the recognizer reads a row of dots as letters when it gets them in one
// line image with a word (issue #4826).
TEST(RowResTest, LeaderStaysAlone) {
  BLOCK_LIST blocks;
  WERD *title = MakeWord({TBOX(10, 10, 30, 40)});
  WERD *leader = MakeWord({TBOX(40, 10, 44, 14), TBOX(50, 10, 54, 14),
                           TBOX(60, 10, 64, 14), TBOX(70, 10, 74, 14),
                           TBOX(80, 10, 84, 14)});
  leader->set_flag(W_REP_CHAR, true);
  WERD *number = MakeWord({TBOX(94, 10, 114, 40)});
  AddRow(&blocks, {title, leader, number});
  PAGE_RES page_res(true, &blocks, nullptr);
  EXPECT_FALSE(leader->flag(W_FUZZY_NON));
  EXPECT_FALSE(number->flag(W_FUZZY_NON));
  // Three words are recognized: the title, the leader and the number.
  PAGE_RES_IT it(&page_res);
  int num_words = 0;
  for (; it.word() != nullptr; it.forward()) {
    ++num_words;
  }
  EXPECT_EQ(num_words, 3);
}

// A leader which is not recognized gets the same character for each blob.
TEST(PageResTest, SetupRepeatedCharGivesOneCharacterPerBlob) {
  UNICHARSET unicharset;
  unicharset.unichar_insert(".");
  WERD *leader = MakeWord({TBOX(40, 10, 44, 14), TBOX(50, 10, 54, 14),
                           TBOX(60, 10, 64, 14), TBOX(70, 10, 74, 14),
                           TBOX(80, 10, 84, 14)});
  leader->set_flag(W_REP_CHAR, true);
  WERD_RES word_res(leader);
  word_res.SetupRepeatedChar(unicharset, unicharset.unichar_to_id("."), -3.0f);
  ASSERT_NE(word_res.best_choice, nullptr);
  EXPECT_EQ(word_res.best_choice->unichar_string(), ".....");
  EXPECT_EQ(word_res.box_word->length(), 5u);
  EXPECT_FALSE(word_res.tess_failed);
  EXPECT_TRUE(word_res.done);
  delete leader;
}

// The whole input word can also be a result of the legacy engine, which
// chops the blobs, so that its best_state counts more pieces than the input
// word has blobs. ReplaceCurrentWord must give the word its blobs back and
// keep its boxes, and the word must not be recognized again, as its blobs
// can be fake.
TEST(PageResTest, ReplaceCurrentWordKeepsBlobsOfChoppedWord) {
  UNICHARSET unicharset;
  BLOCK_LIST blocks;
  AddRow(&blocks, {MakeWord(kInputBlobs)});
  PAGE_RES page_res(false, &blocks, nullptr);
  PAGE_RES_IT it(&page_res);

  WERD_RES *whole =
      MakeLegacyWord(*it.word(), unicharset, kInputBlobs, {5, 5, 5});
  WERD_RES *lstm = MakeLSTMWord({TBOX(60, 10, 70, 30)}, unicharset);
  PointerVector<WERD_RES> words;
  words.push_back(whole);
  words.push_back(lstm);
  it.ReplaceCurrentWord(&words);

  ExpectEachWordOwnedOnce(it.row());
  EXPECT_TRUE(whole->done);
  // The word gets the input blobs back, and no fake blob is needed.
  EXPECT_EQ(3, whole->word->cblob_list()->length());
  EXPECT_EQ(TBOX(10, 10, 50, 30), whole->word->bounding_box());
  ASSERT_EQ(3u, whole->box_word->length());
  for (unsigned i = 0; i < kInputBlobs.size(); ++i) {
    EXPECT_EQ(kInputBlobs[i], whole->box_word->BlobBox(i));
  }
  EXPECT_EQ(1, lstm->word->cblob_list()->length());
  EXPECT_EQ(1u, lstm->box_word->length());
}

// The legacy engine can also make several characters from one blob, so that
// the word has more characters than the input word has blobs. Without the
// fix, ReplaceCurrentWord runs out of fake blobs for the characters which do
// not get the blob, and writes through a null pointer.
TEST(PageResTest, ReplaceCurrentWordKeepsBoxesOfSplitBlob) {
  UNICHARSET unicharset;
  BLOCK_LIST blocks;
  AddRow(&blocks, {MakeWord({TBOX(10, 10, 50, 30)})});
  PAGE_RES page_res(false, &blocks, nullptr);
  PAGE_RES_IT it(&page_res);

  const std::vector<TBOX> char_boxes = {
      TBOX(10, 10, 22, 30), TBOX(24, 10, 36, 30), TBOX(38, 10, 50, 30)};
  WERD_RES *whole =
      MakeLegacyWord(*it.word(), unicharset, char_boxes, {1, 1, 1});
  WERD_RES *lstm = MakeLSTMWord({TBOX(60, 10, 70, 30)}, unicharset);
  PointerVector<WERD_RES> words;
  words.push_back(whole);
  words.push_back(lstm);
  it.ReplaceCurrentWord(&words);

  ExpectEachWordOwnedOnce(it.row());
  EXPECT_TRUE(whole->done);
  EXPECT_EQ(1, whole->word->cblob_list()->length());
  EXPECT_EQ(TBOX(10, 10, 50, 30), whole->word->bounding_box());
  ASSERT_EQ(3u, whole->box_word->length());
  for (unsigned i = 0; i < char_boxes.size(); ++i) {
    EXPECT_EQ(char_boxes[i], whole->box_word->BlobBox(i));
  }
}

} // namespace

} // namespace tesseract
