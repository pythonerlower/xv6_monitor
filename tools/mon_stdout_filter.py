#!/usr/bin/env python3
import sys

# Stream filter:
# - suppress lines that start with MON|
# - keep other stream bytes as interactive as possible


class Filter:
    def __init__(self):
        self.at_line_start = True
        self.probe = ""
        self.suppressing = False

    def feed_char(self, ch, out):
        if self.suppressing:
            if ch == "\n":
                self.suppressing = False
                self.at_line_start = True
            return

        if self.probe:
            self.probe += ch
            if len(self.probe) == 4:
                if self.probe == "MON|":
                    self.probe = ""
                    self.suppressing = True
                    self.at_line_start = False
                    return
                out.write(self.probe)
                out.flush()
                self.at_line_start = False
                self.probe = ""
                return

            if ch == "\n":
                out.write(self.probe)
                out.flush()
                self.probe = ""
                self.at_line_start = True
                return
            return

        if self.at_line_start and ch == "M":
            self.probe = "M"
            return

        out.write(ch)
        out.flush()
        self.at_line_start = (ch == "\n")


def main():
    f = Filter()
    out = sys.stdout
    while True:
        chunk = sys.stdin.read(1024)
        if not chunk:
            break
        for ch in chunk:
            f.feed_char(ch, out)


if __name__ == "__main__":
    main()
