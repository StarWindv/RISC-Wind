#ifndef WDOS_COMMANDS_H
#define WDOS_COMMANDS_H

#include "wdos.h"

typedef struct WdosCommand {
    const char *name;
    const char *usage;
    const char *description;
    int (*handler)(WdosShell *shell, int argc, char **argv);
} WdosCommand;

extern const WdosCommand wdos_commands[];
extern const size_t wdos_command_count;

int wdos_cmd_help(WdosShell *shell, int argc, char **argv);
int wdos_cmd_echo(WdosShell *shell, int argc, char **argv);
int wdos_cmd_history(WdosShell *shell, int argc, char **argv);
int wdos_cmd_cls(WdosShell *shell, int argc, char **argv);
int wdos_cmd_ver(WdosShell *shell, int argc, char **argv);
int wdos_cmd_exit(WdosShell *shell, int argc, char **argv);
int wdos_cmd_run(WdosShell *shell, int argc, char **argv);
int wdos_cmd_sync(WdosShell *shell, int argc, char **argv);
int wdos_cmd_ls(WdosShell *shell, int argc, char **argv);
int wdos_cmd_cd(WdosShell *shell, int argc, char **argv);
int wdos_cmd_pwd(WdosShell *shell, int argc, char **argv);
int wdos_cmd_mkdir(WdosShell *shell, int argc, char **argv);
int wdos_cmd_rmdir(WdosShell *shell, int argc, char **argv);
int wdos_cmd_rm(WdosShell *shell, int argc, char **argv);
int wdos_cmd_mv(WdosShell *shell, int argc, char **argv);
int wdos_cmd_cp(WdosShell *shell, int argc, char **argv);
int wdos_cmd_cat(WdosShell *shell, int argc, char **argv);
int wdos_cmd_write(WdosShell *shell, int argc, char **argv);
int wdos_cmd_stat(WdosShell *shell, int argc, char **argv);
int wdos_cmd_df(WdosShell *shell, int argc, char **argv);
int wdos_cmd_format(WdosShell *shell, int argc, char **argv);
int wdos_cmd_fsck(WdosShell *shell, int argc, char **argv);

#endif
