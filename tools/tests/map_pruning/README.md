Checks patches/STS2Switch/MapPerfPatches.cs against the game's own MapPathPruning on
random maps. The game's source is not part of this repository; decompile
MapPathPruning.cs (ilspycmd) into this folder and run `dotnet run -c Release`.