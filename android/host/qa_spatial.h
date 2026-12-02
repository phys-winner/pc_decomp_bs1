#ifndef BIOSHOCK_QA_SPATIAL_H
#define BIOSHOCK_QA_SPATIAL_H

/* 1 when this console line came from BIOSHOCK_QA_CONSOLE_FILE and is a spatial
 * command (including a malformed one, which is rejected and not forwarded).
 * Cheat-button requests never intercept. */
int qa_spatial_should_intercept(int cheat_request, int from_qa_file, const char *command);

/* Guest thread, machine already entered. May call ProcessEvent once. */
void qa_spatial_run(const char *command);

#endif
