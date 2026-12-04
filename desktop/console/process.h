#pragma once
namespace FarLoom {
// Internal executable mode: owns the unreaped native process group until cleanup.
int superviseNative(int argc, char **argv);
}
