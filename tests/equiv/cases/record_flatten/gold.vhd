library ieee;
use ieee.std_logic_1164.all;

package flat_pkg is
    type req_t is record
        addr  : std_logic_vector(3 downto 0);
        data  : std_logic_vector(7 downto 0);
        flag  : std_logic_vector(1 downto 0);
        valid : std_logic;
    end record;
    type rsp_t is record
        data : std_logic_vector(7 downto 0);
        ack  : std_logic;
    end record;
end package flat_pkg;

library ieee;
use ieee.std_logic_1164.all;
use work.flat_pkg.all;

entity echo is
    port (
        req : in  req_t;
        rsp : out rsp_t
    );
end entity echo;

architecture rtl of echo is
begin
    rsp.data <= req.data xor ("0000" & req.addr);
    rsp.ack  <= req.valid and req.flag(1);
end architecture rtl;

library ieee;
use ieee.std_logic_1164.all;
use work.flat_pkg.all;

entity record_flatten is
    port (
        req    : in  req_t;
        rsp    : out rsp_t;
        mirror : out req_t
    );
end entity record_flatten;

architecture rtl of record_flatten is
begin
    u : entity work.echo port map (req => req, rsp => rsp);
    mirror.addr  <= not req.addr;
    mirror.data  <= req.data;
    mirror.flag  <= req.flag;
    mirror.valid <= req.valid;
end architecture rtl;
