(:version 1
 :servers
 ((:name "nyxt"
   :transport
   (:type                    :http
    :url                     "http://127.0.0.1:7451/mcp"
    :headers
    (("Authorization" :environment "NYXT_MCP_AUTHORIZATION"))
    :connect-timeout-seconds 5)
   :required-p               nil
   :approval                 :prompt)))
