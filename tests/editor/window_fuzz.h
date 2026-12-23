#pragma once

#include <QStringList>

/// Random clicks, drags, keys and text in the editor's window, each run in a program of its own: this one with -play.
/// arguments: how long it goes on in seconds and the first seed. Gives back the program's exit code
int FuzzWindow(const QStringList& arguments);
/// One run, for FuzzWindow: a folder to keep things in, then a file with steps or a seed and how many
int PlayWindow(const QStringList& arguments);
