// The options screen's Update steps for the pages' moves and changes: the
// category cursor, the HUD, sound and sliders pages' cursors and values,
// the buttons and analog pages' cursors, values and leaves
// (--native_front_end, defined in title_screen.cpp). Each takes the step's
// started word and answers true once done; options_pages.cpp runs them.

#include "game/options_pages.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/options_load_save.h"
#include "game/race_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"

SBX_SETTING_DECLARE(bool, native_front_end);

namespace {

using game::FinishNamed;
using game::FrameTable;
using game::LoopNamed;
using game::MenuCursor;
using game::OptionsScreen;
using game::PlayNamed;
using game::UiMovie;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_front_end); }

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
OptionsScreen* Options() { return At<OptionsScreen>(Global(game::kOptionsScreen)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(game::kOptionsCursor)); }
UiMovie* Movie() { return game::FindMovie(game::kOptionsMovie); }

using game::PlayAnimation;

// The UI movie calls (UiMovie::Loop, Finish, ClearText and RestartTextScroll
// have no plain functions declared).
void Loop(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DF98, movie, scene, animation);  // UiMovie::Loop
}
void Finish(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DFF8, movie, scene, animation);  // UiMovie::Finish
}
void ClearHelpText(Guest& g, UiMovie* movie) {
  g.Call(sub_8211C640, movie, 2, 0u);  // UiMovie::ClearText
}
// The page's help text (string `help`) from its start.
void SetHelpText(Guest& g, UiMovie* movie, uint32_t help) {
  game::SetSceneText(g, movie, 2, 0, help);
  g.Call(sub_8211C7C8, movie, 2, 0u);  // UiMovie::RestartTextScroll
}
// A named animation played and looped.
void PlayNamedLooped(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  LoopNamed(movie, named);
}
// A named animation played to its end at once.
void PlayNamedToEnd(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named, 1);
  FinishNamed(g, movie, named);
}
using game::CopyBlock;

// The up or down highlight of a page's arrows (`up` and `up + 1`), played
// on a plain move.
void PlayMoveArrow(Guest& g, UiMovie* movie, int32_t up) {
  const int32_t moved = Cursor()->moved;
  if (moved == 1) {
    PlayNamed(g, movie, up + 1);
  } else if (moved == -1) {
    PlayNamed(g, movie, up);
  }
}

// The buttons and analog inputs in the pages' list order (the buttons' 7th
// and 10th swapped, the analog's 5th and 6th).
constexpr int32_t kButtons = 13;
constexpr int32_t kAnalogs = 7;
constexpr uint8_t kButtonListOrder[kButtons] = {0, 1, 2, 3, 4, 5, 6, 10, 8, 9, 7, 11, 12};
constexpr uint8_t kAnalogListOrder[kAnalogs] = {0, 1, 2, 3, 5, 4, 6};

void FillButtonList(FrameTable& list) {
  const OptionsScreen* options = Options();
  for (int32_t i = 0; i < kButtons; i++) {
    list.Set(i, options->buttons[kButtonListOrder[i]]);
  }
}
void FillAnalogList(FrameTable& list) {
  const OptionsScreen* options = Options();
  for (int32_t i = 0; i < kAnalogs; i++) {
    list.Set(i, options->analog[kAnalogListOrder[i]]);
  }
}

// The analog pages' picture highlights by picture: the first (`odd`, 673 on)
// played before the second (674 on), which loops; picture 10 is 693/694.
void FillAnalogHighlights(FrameTable& odd, FrameTable& even, int32_t count) {
  for (int32_t i = 0; i < count; i++) {
    odd.Set(i, 673 + 2 * i);
    even.Set(i, 674 + 2 * i);
  }
}

// A list page's picture highlight moved from picture `from` to `to` (the
// pair from `first`'s and `second`'s tables), the picture shown.
void MovePictureHighlight(Guest& g, UiMovie* movie, const FrameTable& first,
                          const FrameTable& second, int32_t from, int32_t to,
                          void (*show)(int32_t)) {
  FinishNamed(g, movie, first[from]);
  FinishNamed(g, movie, second[from]);
  PlayNamed(g, movie, first[to]);
  const int32_t looped = second[to];
  PlayNamed(g, movie, looped);
  LoopNamed(movie, looped);
  show(to);
}
void ShowPictureHighlight(Guest& g, UiMovie* movie, const FrameTable& first,
                          const FrameTable& second, int32_t to, void (*show)(int32_t)) {
  PlayNamed(g, movie, first[to]);
  const int32_t looped = second[to];
  PlayNamed(g, movie, looped);
  LoopNamed(movie, looped);
  show(to);
}

// The bottom row's OK (`ok`) and Default (`ok + 1`) highlights swapped to
// the one picked.
void SwapBottomHighlight(Guest& g, UiMovie* movie, int32_t ok, bool default_picked) {
  if (default_picked) {
    FinishNamed(g, movie, ok);
    PlayNamedLooped(g, movie, ok + 1);
  } else {
    FinishNamed(g, movie, ok + 1);
    PlayNamedLooped(g, movie, ok);
  }
}

// The steps' end: the movie run, done.
bool RunAndDone(Guest& g, UiMovie* movie) {
  game::RunMovie(g, movie);
  return true;
}

}  // namespace

namespace game {

// Step 1 and 2, Options::LeaveButtons and LeaveAnalog: the row's
// highlights ended, the edits put back to the current settings, then ten
// passes of the movie.
bool LeaveButtons(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 352);
  UiMovie* movie = Movie();
  FrameTable second(frame, 240);
  FrameTable list(frame, 96);
  FrameTable first(frame, 160);
  second.Fill(423, 2, 17);
  FillButtonList(list);
  first.Fill(422, 2, 17);
  if (*started == 0) {
    Options()->wait_ticks = 0;
    const MenuCursor* cursor = Cursor();
    const int32_t row = cursor->row;
    if (row != kButtons) {
      FinishNamed(g, movie, row - int32_t(cursor->unknown_48) + 407);
      const int32_t code = list[row];
      FinishNamed(g, movie, first[code]);
      FinishNamed(g, movie, second[code]);
      ShowButtonPicture(-1);
    } else {
      FinishNamed(g, movie, Options()->bottom_column != 0 ? 354 : 353);
    }
    OptionsScreen* options = Options();
    CopyBlock(g, options->buttons, options->current_buttons, sizeof(OptionsScreen::buttons));
    ShowButtonList(g);
    ShowButtonClashes(g);
    *started = 1;
  }
  RunMovie(g, movie);
  Options()->wait_ticks = Options()->wait_ticks + 1;
  return Options()->wait_ticks >= 10;
}

bool LeaveAnalog(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 240);
  UiMovie* movie = Movie();
  FrameTable second(frame, 160);
  FrameTable list(frame, 96);
  FrameTable first(frame, 128);
  FillAnalogList(list);
  FillAnalogHighlights(first, second, 6);
  first.Set(6, 693);
  second.Set(6, 694);
  if (*started == 0) {
    Options()->wait_ticks = 0;
    const MenuCursor* cursor = Cursor();
    const int32_t row = cursor->row;
    if (row != kAnalogs) {
      FinishNamed(g, movie, row - int32_t(cursor->unknown_48) + 658);
      const int32_t picture = AnalogPicture(list[row]);
      FinishNamed(g, movie, first[picture]);
      FinishNamed(g, movie, second[picture]);
      ShowAnalogPicture(-1);
    } else {
      FinishNamed(g, movie, Options()->bottom_column != 0 ? 605 : 604);
    }
    OptionsScreen* options = Options();
    CopyBlock(g, options->analog, options->current_analog, sizeof(OptionsScreen::analog));
    ShowAnalogList(g);
    ShowAnalogClashes(g);
    *started = 1;
  }
  RunMovie(g, movie);
  Options()->wait_ticks = Options()->wait_ticks + 1;
  return Options()->wait_ticks >= 10;
}

// Step 6, Options::MoveCategory: the category list's highlight moved, the
// category's pictures, the arrow (wrapping) or the up or down highlight, and
// its help text.
bool MoveCategory(Guest& g, u32_be* started) {
  constexpr uint32_t kCategories = 0x8200A498;  // .rdata: 7 per context, -1 ends.
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  auto category = [] {
    const uint32_t index = uint32_t(Options()->context) * 7 + uint32_t(int32_t(Cursor()->row));
    return int32_t(*guest::Element<i32_be>(kCategories, index));
  };
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    const int32_t previous = Cursor()->previous_row;
    MoviePicture* picture = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, -1, 28));
    picture->texture_entry = uint32_t(category());
    picture = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, -1, 29));
    picture->texture_entry = uint32_t(category());
    Finish(g, movie, -1, 2);
    PlayAnimation(g, movie, -1, 2, 1);
    Finish(g, movie, 21, previous + 2);
    PlayAnimation(g, movie, 21, row + 2, 1);
    Loop(g, movie, 21, row + 2);
    Finish(g, movie, 21, 12);
    Finish(g, movie, 21, 13);
    const MenuCursor* cursor = Cursor();
    const bool wrapped = (row == 0 && previous == cursor->last_row) ||
                         (row == cursor->last_row && previous == 0);
    if (wrapped) {
      SetCategoryArrow(row * 40);
    } else if (cursor->moved == 1) {
      PlayAnimation(g, movie, 21, 13);
    } else if (cursor->moved == -1) {
      PlayAnimation(g, movie, 21, 12);
    }
    SetSceneText(g, movie, 2, 0, uint32_t(category() + 983));
    g.Call(sub_8211C7C8, movie, 2, 0u);  // UiMovie::RestartTextScroll
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 10, Options::MoveHudCursor: the row highlight moved (rows 0 to 3, then
// OK or Default; leaving the bottom row puts OK back and the arrow on
// wrapping), the up or down highlight and the row's help text.
bool MoveHudCursor(Guest& g, u32_be* started) {
  constexpr int32_t kBottomRow = 4;
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    auto bottom_animation = [] { return Options()->bottom_column == 1 ? 1 : 2; };
    if (previous < kBottomRow) {
      Finish(g, movie, 5, previous + 4);
    } else {
      Finish(g, movie, 5, bottom_animation());
      if (row == 0) {
        SetHudArrow(0);
      } else if (row == 3) {
        SetHudArrow(120);
      }
      Options()->bottom_column = 1;
    }
    const int32_t animation = row < kBottomRow ? row + 4 : bottom_animation();
    PlayAnimation(g, movie, 5, animation);
    Loop(g, movie, 5, animation);
    FinishNamed(g, movie, 15);
    FinishNamed(g, movie, 14);
    if (previous != kBottomRow) {
      if (row == kBottomRow) {
        ClearHelpText(g, movie);
        *started = 1;
        return RunAndDone(g, movie);
      }
      PlayMoveArrow(g, movie, 14);
    }
    if (row < kBottomRow) {
      SetHelpText(g, movie, uint32_t(row + 990));
    } else {
      ClearHelpText(g, movie);
    }
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 14, Options::MoveSoundCursor: the row highlight moved (the volumes,
// OK or Default, the music track), the up or down highlight between the
// volumes and the row's help text.
bool MoveSoundCursor(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t previous = uint32_t(int32_t(Cursor()->previous_row));
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    auto bottom_animation = [] { return Options()->bottom_column == 1 ? 4 : 3; };
    switch (previous) {
      case 0: Finish(g, movie, 6, 1); break;
      case 1: Finish(g, movie, 6, 2); break;
      case 2:
        Finish(g, movie, 6, bottom_animation());
        if (row == 0) {
          SetSoundArrow(0);
        } else if (row == 1) {
          SetSoundArrow(40);
        }
        Options()->bottom_column = 0;
        break;
      case 3:
        Finish(g, movie, 6, 5);
        if (row == 0) {
          SetSoundArrow(0);
        }
        break;
      default: break;
    }
    static constexpr int32_t kRowAnimations[4] = {1, 2, 0, 5};
    if (row <= 3) {
      PlayAnimation(g, movie, 6, row == 2 ? bottom_animation() : kRowAnimations[row]);
      LoopLastStarted(g, movie);
    }
    FinishNamed(g, movie, 89);
    FinishNamed(g, movie, 90);
    if (previous != 2 && row != 2 && previous != 3 && row != 3) {
      PlayMoveArrow(g, movie, 89);
    }
    static constexpr uint32_t kHelp[4] = {994, 995, 0, 996};
    if (row == 2) {
      ClearHelpText(g, movie);
    } else if (row <= 3) {
      SetSceneText(g, movie, 2, 0, kHelp[row]);
    }
    g.Call(sub_8211C7C8, movie, 2, 0u);  // UiMovie::RestartTextScroll
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 15, Options::ChangeSoundValue: on the bottom row OK's and Default's
// highlights swapped; else the volumes' numbers and the track's name.
bool ChangeSoundValue(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    if (Cursor()->row == 2) {
      if (Options()->bottom_column == 1) {
        Finish(g, movie, 6, 3);
        PlayAnimation(g, movie, 6, 4);
      } else {
        Finish(g, movie, 6, 4);
        PlayAnimation(g, movie, 6, 3);
      }
      LoopLastStarted(g, movie);
    } else {
      MovieGroup* music = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 6, 6));
      MovieGroup* effects = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 6, 7));
      ShowVolumeNumber(g, music, Options()->music_volume);
      ShowVolumeNumber(g, effects, Options()->effects_volume);
      ShowMusicName(g, Options()->music_track);
    }
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Steps 18 and 22, Options::MoveSlidersCursor and MoveSlidersCursor2P: the
// row highlight moved (named from `first_row`, the bottom row's OK and
// Default after the three sliders; leaving it puts OK back and the arrow on
// wrapping), the up or down highlight (`up`) and, on the one player page,
// the row's help text.
bool MoveSlidersCursor(Guest& g, u32_be* started, bool two_players) {
  constexpr uint32_t kBottomRow = 3;
  const int32_t first_row = two_players ? 341 : 226;
  const int32_t up = two_players ? 243 : 182;
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t previous = uint32_t(int32_t(Cursor()->previous_row));
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    auto bottom_named = [&] { return first_row + (Options()->bottom_column == 0 ? 3 : 4); };
    if (previous < kBottomRow) {
      FinishNamed(g, movie, first_row + int32_t(previous));
    } else if (previous == kBottomRow) {
      FinishNamed(g, movie, bottom_named());
      Options()->bottom_column = 0;
      const int32_t arrow = row == 0 ? 0 : (row == 2 ? 80 : -1);
      if (arrow != -1) {
        if (two_players) {
          SetSlidersArrow2P(arrow);
        } else {
          SetSlidersArrow(arrow);
        }
      }
    }
    if (row <= kBottomRow) {
      PlayNamedLooped(g, movie, row < kBottomRow ? first_row + int32_t(row) : bottom_named());
    }
    FinishNamed(g, movie, up);
    FinishNamed(g, movie, up + 1);
    if (two_players) {
      if (row != kBottomRow && previous != kBottomRow) {
        PlayMoveArrow(g, movie, up);
      }
    } else if (row == kBottomRow) {
      ClearHelpText(g, movie);
    } else {
      if (previous != kBottomRow) {
        PlayMoveArrow(g, movie, up);
      }
      SetHelpText(g, movie, row + 997);
    }
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Steps 19 and 23, Options::ChangeSlider and ChangeSlider2P: on the bottom
// row OK's and Default's highlights swapped; else the sliders' numbers.
bool ChangeSlider(Guest& g, u32_be* started, bool two_players) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    if (Cursor()->row == 3) {
      // (Any nonzero choice reads as Default here.)
      SwapBottomHighlight(g, movie, two_players ? 344 : 229, Options()->bottom_column != 0);
    } else if (two_players) {
      ShowSliderNumbers2P(g);
    } else {
      ShowSliderNumbers(g);
    }
    *started = 1;
  }
  return RunAndDone(g, movie);
}

}  // namespace game

namespace {

// The buttons and analog pages' cursor moves (steps 26 and 34): the row
// highlight (named from `first_row`; the bottom row's OK and Default at
// `ok`, its mark `ok - 1`, each row's way there `marks[row]`) and the
// picture highlight moved from the row before's picture to the row's.
struct ListPage {
  int32_t rows;
  int32_t first_row;
  int32_t ok;
  int32_t (*picture)(int32_t value);  // A slot's value's picture.
  void (*show_picture)(int32_t picture);
};

int32_t ButtonPicture(int32_t code) { return code; }

void MoveListCursor(Guest& g, UiMovie* movie, const ListPage& page, const FrameTable& list,
                    const FrameTable& first, const FrameTable& second, const FrameTable& marks) {
  const int32_t previous = Cursor()->previous_row;
  const int32_t row = Cursor()->row;
  auto bottom_named = [&] { return Options()->bottom_column == 1 ? page.ok + 1 : page.ok; };
  if (previous < page.rows) {
    FinishNamed(g, movie, previous + page.first_row);
  } else {
    FinishNamed(g, movie, bottom_named());
    PlayNamedToEnd(g, movie, page.ok - 1);
    Options()->bottom_column = 0;
  }
  int32_t looped;
  if (row < page.rows) {
    looped = row + page.first_row;
    PlayNamed(g, movie, looped);
  } else {
    PlayNamedToEnd(g, movie, marks[previous]);
    looped = bottom_named();
    PlayNamed(g, movie, looped);
  }
  LoopNamed(movie, looped);
  if (row == page.rows) {
    FinishNamed(g, movie, second[page.picture(list[previous])]);
    page.show_picture(-1);
  } else if (previous == page.rows) {
    ShowPictureHighlight(g, movie, first, second, page.picture(list[row]), page.show_picture);
  } else {
    const int32_t from = page.picture(list[previous]);
    const int32_t to = page.picture(list[row]);
    if (from != to) {
      MovePictureHighlight(g, movie, first, second, from, to, page.show_picture);
    }
  }
}

}  // namespace

namespace game {

// Step 26, Options::MoveButtonsCursor.
bool MoveButtonsCursor(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 432);
  UiMovie* movie = Movie();
  FrameTable second(frame, 160);
  FrameTable list(frame, 96);
  FrameTable first(frame, 240);
  FrameTable marks(frame, 320);
  second.Fill(423, 2, 17);
  FillButtonList(list);
  first.Fill(422, 2, 17);
  marks.Fill(356, 4, 13);
  if (*started == 0) {
    const ListPage page = {kButtons, 407, 353, ButtonPicture, ShowButtonPicture};
    MoveListCursor(g, movie, page, list, first, second, marks);
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 34, Options::MoveAnalogCursor.
bool MoveAnalogCursor(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 336);
  UiMovie* movie = Movie();
  FrameTable second(frame, 128);
  FrameTable list(frame, 96);
  FrameTable first(frame, 176);
  FrameTable marks(frame, 224);
  FillAnalogList(list);
  FillAnalogHighlights(first, second, 11);
  marks.Fill(607, 4, 13);
  if (*started == 0) {
    const ListPage page = {kAnalogs, 658, 604, AnalogPicture, ShowAnalogPicture};
    MoveListCursor(g, movie, page, list, first, second, marks);
    *started = 1;
  }
  return RunAndDone(g, movie);
}

}  // namespace game

namespace {

// The buttons pages' slots in list order.
i32_be* ButtonSlot(int32_t row) { return &Options()->buttons[kButtonListOrder[row]]; }
i32_be* AnalogSlot(int32_t row) { return &Options()->analog[kAnalogListOrder[row]]; }

// The button row's code one step on (OptionsScreen::buttons_step): the
// first row picks between two codes, rows 1 and 2 from the wide list, the
// rest from the plain one; the 12th row (11) as the first. -1 none.
int32_t CycleButtonRow(int32_t row, int32_t code) {
  const int32_t step = Options()->buttons_step;
  if (row == 0 || row == 11) {
    return game::CycleButtonPair(code, step);
  }
  if (row == 1 || row == 2) {
    return game::CycleButtonWide(code, step);
  }
  return game::CycleButton(code, step);
}

}  // namespace

namespace game {

// Step 27, Options::ChangeButton: the row's button one step on (the
// picture highlight moved with it) or, on the bottom row, OK's and Default's
// highlights swapped; the clash marks.
bool ChangeButton(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 368);
  UiMovie* movie = Movie();
  FrameTable second(frame, 160);
  FrameTable first(frame, 240);
  second.Fill(423, 2, 17);
  first.Fill(422, 2, 17);
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    if (row >= 0 && row < kButtons) {
      i32_be* slot = ButtonSlot(row);
      const int32_t old_code = *slot;
      const int32_t new_code = CycleButtonRow(row, old_code);
      if (old_code != -1 && new_code != -1) {
        if (old_code != new_code) {
          MovePictureHighlight(g, movie, first, second, old_code, new_code, ShowButtonPicture);
        }
        *slot = new_code;
        ShowButtonList(g);
      }
    } else if (row == kButtons) {
      SwapBottomHighlight(g, movie, 353, Options()->bottom_column == 1);
    }
    ShowButtonClashes(g);
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 31, Options::ChangeButton2P: as ChangeButton on the two players'
// page, without the picture.
bool ChangeButton2P(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    if (row >= 0 && row < kButtons) {
      i32_be* slot = ButtonSlot(row);
      const int32_t old_code = *slot;
      const int32_t new_code = CycleButtonRow(row, old_code);
      if (old_code != -1 && new_code != -1) {
        *slot = new_code;
        ShowButtonList2P(g);
      }
    } else if (row == kButtons) {
      SwapBottomHighlight(g, movie, 527, Options()->bottom_column == 1);
    }
    ShowButtonClashes2P(g);
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 35, Options::ChangeAnalog: the row's input one step on
// (OptionsScreen::analog_step; the picture highlight moved with it) or, on
// the bottom row, OK's and Default's highlights swapped; the clash marks.
bool ChangeAnalog(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 288);
  UiMovie* movie = Movie();
  FrameTable second(frame, 128);
  FrameTable first(frame, 176);
  FillAnalogHighlights(first, second, 11);
  if (*started == 0) {
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    int32_t old_code = -1;
    int32_t new_code = -1;
    if (row < uint32_t(kAnalogs)) {
      old_code = *AnalogSlot(int32_t(row));
      new_code = CycleAnalog(old_code, Options()->analog_step);
    } else if (row == uint32_t(kAnalogs)) {
      SwapBottomHighlight(g, movie, 604, Options()->bottom_column == 1);
    }
    const int32_t from = AnalogPicture(old_code);
    const int32_t to = AnalogPicture(new_code);
    if (from != -1 && to != -1) {
      if (old_code != new_code) {
        MovePictureHighlight(g, movie, first, second, from, to, ShowAnalogPicture);
      }
      *AnalogSlot(int32_t(row)) = new_code;
      ShowAnalogList(g);
    }
    ShowAnalogClashes(g);
    *started = 1;
  }
  return RunAndDone(g, movie);
}

// Step 39, Options::ChangeAnalog2P: as ChangeAnalog on the two players'
// page, without the picture; the fifth row doesn't change.
bool ChangeAnalog2P(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    if (row >= 0 && row < kAnalogs && row != 4) {
      i32_be* slot = AnalogSlot(row);
      const int32_t old_code = *slot;
      const int32_t new_code = CycleAnalog(old_code, Options()->analog_step);
      if (old_code != -1 && new_code != -1) {
        *slot = new_code;
        ShowAnalogList2P(g);
      }
    } else if (row == kAnalogs) {
      SwapBottomHighlight(g, movie, 766, Options()->bottom_column == 1);
    }
    ShowAnalogClashes2P(g);
    *started = 1;
  }
  return RunAndDone(g, movie);
}

}  // namespace game

// ---- Adapters: r3 the started word, the answer in r3.

#define SBX_OPTIONS_STEP(name, call)          \
  extern "C" REX_FUNC(name) {           \
    REX_FUNC_PROLOGUE();                         \
    if (!On()) {                                 \
      __imp__##name(ctx, base);           \
      return;                                    \
    }                                            \
    Guest g(ctx, base);                          \
    u32_be* started = At<u32_be>(ctx.r3.u32);    \
    ctx.r3.u64 = (call) ? 1 : 0;                 \
  }
SBX_OPTIONS_STEP(sub_821C0CD8, game::LeaveButtons(g, started))            // step 1
SBX_OPTIONS_STEP(sub_821C0F78, game::LeaveAnalog(g, started))             // step 2
SBX_OPTIONS_STEP(sub_821C1150, game::MoveCategory(g, started))            // step 6
SBX_OPTIONS_STEP(sub_821C1398, game::MoveHudCursor(g, started))           // step 10
SBX_OPTIONS_STEP(sub_821C1578, game::MoveSoundCursor(g, started))         // step 14
SBX_OPTIONS_STEP(sub_821C17E8, game::ChangeSoundValue(g, started))        // step 15
SBX_OPTIONS_STEP(sub_821C1908, game::MoveSlidersCursor(g, started, false))  // step 18
SBX_OPTIONS_STEP(sub_821C1B60, game::ChangeSlider(g, started, false))     // step 19
SBX_OPTIONS_STEP(sub_821C1C60, game::MoveSlidersCursor(g, started, true))   // step 22
SBX_OPTIONS_STEP(sub_821C1E80, game::ChangeSlider(g, started, true))      // step 23
SBX_OPTIONS_STEP(sub_821C1F80, game::MoveButtonsCursor(g, started))       // step 26
SBX_OPTIONS_STEP(sub_821C23C0, game::ChangeButton(g, started))            // step 27
SBX_OPTIONS_STEP(sub_821C2750, game::ChangeButton2P(g, started))          // step 31
SBX_OPTIONS_STEP(sub_821C2958, game::MoveAnalogCursor(g, started))        // step 34
SBX_OPTIONS_STEP(sub_821C2D30, game::ChangeAnalog(g, started))            // step 35
SBX_OPTIONS_STEP(sub_821C2FF0, game::ChangeAnalog2P(g, started))          // step 39
#undef SBX_OPTIONS_STEP
