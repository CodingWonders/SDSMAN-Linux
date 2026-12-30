// Pictures of the accounts, kept on this computer.
#pragma once
#include "ui.h"

struct Bitmap {
    int width = 0, height = 0;
    std::vector<unsigned char> rgb;
    static Bitmap read(const std::string &file); // blocking; PNG, or anything ImageMagick reads
    Bitmap crop(double x, double y, double side, int size) const; // a square part, scaled
};
Pixmap makePixmap(const Bitmap &picture);  // for the depth of the screen; None when it cannot
Pixmap initialsPixmap(const std::string &account, int size);
Bitmap accountPicture(const std::string &account); // empty when there is none
void saveAccountPicture(const std::string &account, const Bitmap &picture);
void removeAccountPicture(const std::string &account);
Task<Bitmap> cropDialog(Bitmap picture);  // empty when cancelled
