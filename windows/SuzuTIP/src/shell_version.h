// ASCII only: shell.rc includes this file and rc.exe reads it with the system code page.
// Number of the shell SuzuTIP.dll. Add 1 only when the shell sources change (see CMakeLists.txt).
// The installer replaces the shell only for a larger number, and then running apps need a restart.
#define SUZU_TIP_SHELL_VERSION 1
