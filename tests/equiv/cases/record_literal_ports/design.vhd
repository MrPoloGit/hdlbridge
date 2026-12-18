-- Record values that only a port gives a type: two records hold the same fields in another order.
library ieee;
use ieee.std_logic_1164.all;

package record_literal_pkg is
    type a_rsp_t is record
        data : std_logic_vector(3 downto 0);
        ack  : std_logic;
    end record;
    type b_rsp_t is record
        ack  : std_logic;
        data : std_logic_vector(3 downto 0);
    end record;
    constant a_done : a_rsp_t := (data => "0110", ack => '0');
    constant b_done : b_rsp_t := (data => "1010", ack => '1');
end package;

library ieee;
use ieee.std_logic_1164.all;
use work.record_literal_pkg.all;

entity take_a is
    port (
        r    : in  a_rsp_t;
        sel  : in  std_logic;
        ack  : out std_logic;
        data : out std_logic_vector(3 downto 0));
end entity;

architecture rtl of take_a is
begin
    ack <= r.ack xor sel;
    data <= r.data;
end architecture;

library ieee;
use ieee.std_logic_1164.all;
use work.record_literal_pkg.all;

entity take_b is
    port (
        r    : in  b_rsp_t;
        sel  : in  std_logic;
        ack  : out std_logic;
        data : out std_logic_vector(3 downto 0));
end entity;

architecture rtl of take_b is
begin
    ack <= r.ack xor sel;
    data <= r.data;
end architecture;

library ieee;
use ieee.std_logic_1164.all;
use work.record_literal_pkg.all;

entity record_literal_ports is
    port (
        sel                  : in  std_logic_vector(3 downto 0);
        w_ack, x_ack         : out std_logic;
        y_ack, z_ack         : out std_logic;
        w_data, x_data       : out std_logic_vector(3 downto 0);
        y_data, z_data       : out std_logic_vector(3 downto 0));
end entity;

architecture rtl of record_literal_ports is
begin
    w : entity work.take_a port map (r => a_done, sel => sel(0), ack => w_ack, data => w_data);
    x : entity work.take_b port map (r => b_done, sel => sel(1), ack => x_ack, data => x_data);
    y : entity work.take_a
        port map (r => (data => "0011", ack => '1'), sel => sel(2), ack => y_ack, data => y_data);
    z : entity work.take_b
        port map (r => (data => "1100", ack => '0'), sel => sel(3), ack => z_ack, data => z_data);
end architecture;
