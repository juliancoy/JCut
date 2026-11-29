#include "editor_application.h"
#include "audio_alignment_cli.h"
#include <cstring>

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--align-audio") == 0)
            return runAudioAlignmentCli(argc, argv);
    return runJcutQtApplication(argc, argv);
}
