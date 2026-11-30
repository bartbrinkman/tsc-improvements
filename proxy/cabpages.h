#pragma once
#include <windows.h>
#include <cstdint>

// The pages of the interactive cab display (see cabscreen.h). A helper thread draws them with GDI
// in the style of the original NS train display, reads the train through the game's RailDriver
// interface (plugins/RailDriver64.dll, its table is shared memory) and sets controls when a button
// is clicked. The logical page is 544 x 397 units: the texels of the display on the cab atlas.
namespace tscfix::cabpages {

void Start(int width, int height);  // picture size in pixels; starts the helper thread (once)
// Copies the newest picture to dst (rows of width 32-bit pixels, alpha set to 255) when its version
// differs from seen; then seen is the new version. Returns true when it copied.
bool Take(unsigned& seen, uint8_t* dst, int pitch);
void Click(float x, float y);  // x and y from 0 to 1 over the page
void Shown();                  // the display was drawn in this frame
void SetUnitNumber(int number);  // the driven unit's number, as the cab model's number digits show it
// The player's train (trainconsist): per vehicle from one end to the other, the texts its scripts
// set on its displays (joined with '|'), whether it stands reversed and whether it is an engine
// (a car with traction). The train's setup file turns the texts into the unit number its model shows.
constexpr int kTrainText = 128;
void SetTrain(const char (*texts)[kTrainText], const bool* flipped, const bool* motor, int count);

}  // namespace tscfix::cabpages
