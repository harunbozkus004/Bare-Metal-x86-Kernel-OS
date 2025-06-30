#pragma once
#include "fs/vfs.h"

// Creates a connected pair of pipe ends (each with one reference).
int pipe_create(File** read_end, File** write_end);
