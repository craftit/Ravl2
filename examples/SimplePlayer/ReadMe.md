
# SimplePlayer

SimplePlayer is a small Qt application for opening and playing video files with Ravl2.

Run the application with an optional video file path. If no path is provided, it tries to open `data/sample-5s.mp4` from the project resources.

Use the controls to play or pause, stop and rewind, seek with the timeline, or step between frames. Playback uses the video's reported frame rate when it is constant, and falls back to 25 fps for variable or unavailable frame rates.

The example is built only when the optional `Ravl2Qt` target is available.