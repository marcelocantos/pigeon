# Notes of the conversion from pigeon's protocol/pathswitch.yaml

- Backend: guard challenge_valid is a fact the executor supplies (it reads offer_challenge, which Backend does not hold)
- Backend: guard challenge_invalid is a fact the executor supplies (it reads offer_challenge, which Backend does not hold)
- Backend: guard lan_server_available is a fact the executor supplies (it reads lan_server_addr, which Backend does not hold)
- Client: guard lan_enabled is a fact the executor supplies (it is the constant TRUE in the model, and a callback in the executors)
- Client: guard lan_disabled is a fact the executor supplies (it is the constant FALSE in the model, and a callback in the executors)
- Relay: bridged_recv_relay_resume is marked unreachable: nothing in the protocol sends relay_resume
