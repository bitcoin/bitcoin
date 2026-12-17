Updated settings
----------------

- The `-onlynet` startup option has been renamed to `-outboundnet`, since it
  only restricts automatic outbound connections (inbound and manual connections
  may still be established on other networks). `-onlynet` remains as a
  deprecated alias and will be removed in a future release. (#37048)
