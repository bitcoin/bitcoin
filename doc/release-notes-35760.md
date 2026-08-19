Wallet
------

- Wallets with corrupted transactions will no longer force a rescan on loading.
These wallets will instead be reported as being corrupted and not be loaded.
The only method to recover from corruption is to restore a backup. (#35760)
