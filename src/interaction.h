#pragma once

struct AquariumInput
{
    float currentX;
    float currentY;
    bool feed;
    bool shake;
    bool moving;
};

void startInteraction();
void pollInteraction();
AquariumInput takeAquariumInput();
void logAquariumEvent(const char *action, unsigned count);
