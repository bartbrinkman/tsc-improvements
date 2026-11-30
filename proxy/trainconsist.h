#pragma once
#include <windows.h>

// The player's train as the engine has it: its vehicles from one end to the other, each with its
// orientation and the unit number its model shows. Read on the game thread from the scripts'
// GetIsPlayer call (the scripts of the player's train make it), at most once a second; the cab
// display gets the list (cabpages::SetTrain).
//
// The unit number is the text a vehicle's own script sets on its number display (the NS SLT's
// script: digitaldisplay_treinstel:SetText with the unit number, once): the SetText binding is
// watched, and the text is kept for the script that made the call (four digits only, so a speed
// text is not taken).
namespace tscfix::trainconsist {

struct Vehicle {
    wchar_t unit[8];  // the unit number its model shows ("" when it has none: not a cab car)
    bool flipped;     // the vehicle stands reversed in the train
};

bool Install(HMODULE engine);

}  // namespace tscfix::trainconsist
