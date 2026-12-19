Updated settings
----------------

- IPC listeners configured with `-ipcbind` now reserve and accept
  up to 16 client connections by default, with a maximum of 256. The limit can
  be set per listener by appending `,max-connections=<n>` to the bind address,
  for example `-ipcbind=unix:/path_to_socket_file.sock,max-connections=8`.
  Unix socket paths in `-ipcbind` are now URL-decoded. (#35037)

- Startup now fails with an error, instead of only a warning, when other
  settings use every available file descriptor and leave no room for peer
  connections. Set `-maxconnections=0` to start with only `-connect` and
  `-addnode` connections. (#37237)
