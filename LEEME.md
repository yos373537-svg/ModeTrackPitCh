# ModeTrack PitCh 0.1 (fases 1 y 3, parciales)
Compilar (Windows: Visual Studio 2022 + CMake; macOS: Xcode):

    cmake -B build
    cmake --build build --config Release

Resultado en build/PitCh_artefacts/Release/. Copie el .vst3 a C:\Program Files\Common Files\VST3.
Pruebas del motor: g++ -O2 -std=c++17 tests.cpp -o tests && ./tests

Perillas: arrastrar; Shift = fino; doble clic = escribir valor; Alt+clic = restablecer.
Limitaciones: solo voz monofónica; sin preservación de formantes; la tonalidad se estima, no se aplica sola.
JUCE tiene su propia licencia: revísela antes de vender el producto.
