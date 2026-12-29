#pragma once
void race_end_patch(void);
void profile_save_frame(void); // every frame, on the game thread
void profile_save_flush(void); // the profile is in its file when it returns
