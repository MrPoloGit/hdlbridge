library ieee;
use ieee.std_logic_1164.all;

package link_pkg is
    type req_t is record
        addr  : std_logic_vector(3 downto 0);
        data  : std_logic_vector(7 downto 0);
        valid : std_logic;
    end record;
    type rsp_t is record
        data : std_logic_vector(7 downto 0);
        ack  : std_logic;
    end record;
end package link_pkg;

library ieee;
use ieee.std_logic_1164.all;
use work.link_pkg.all;

entity responder is
    port (
        req : in  req_t;
        rsp : out rsp_t
    );
end entity responder;

architecture rtl of responder is
begin
    rsp.data(7 downto 4) <= req.data(3 downto 0);
    rsp.data(3 downto 0) <= req.addr;
    rsp.ack              <= req.valid and req.data(7);
end architecture rtl;

library ieee;
use ieee.std_logic_1164.all;
use work.link_pkg.all;

entity record_ports is
    port (
        a     : in  std_logic_vector(3 downto 0);
        d     : in  std_logic_vector(7 downto 0);
        valid : in  std_logic;
        q     : out std_logic_vector(7 downto 0);
        ack   : out std_logic
    );
end entity record_ports;

architecture rtl of record_ports is
    signal req : req_t;
    signal rsp : rsp_t;
begin
    req.addr  <= a;
    req.data  <= d;
    req.valid <= valid;
    u : entity work.responder port map (req => req, rsp => rsp);
    q   <= rsp.data;
    ack <= rsp.ack;
end architecture rtl;
