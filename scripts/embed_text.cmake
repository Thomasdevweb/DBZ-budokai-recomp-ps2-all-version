# FR : Intègre un fichier texte comme tableau C (source GLSL pour OpenGL).
# Writes the text file IN as a C array of bytes named NAME (with a final
# 0) into the header OUT. cmake -DIN=... -DOUT=... -DNAME=... -P embed_text.cmake
# (DEC-079: the GLSL source compiled at run time by the OpenGL backend).
file(READ "${IN}" hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n" bytes "${bytes}")
file(WRITE "${OUT}" "// generated from ${IN}\nstatic const char ${NAME}[] = {\n${bytes}0x00};\n")
