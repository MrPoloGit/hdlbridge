-- Records and vectors read back after being assigned: only the fields read are copied, a record
-- read whole is copied whole, and writes go to the signal, never to a copy of it.
library ieee;
use ieee.std_logic_1164.all;

entity read_back_fields is
    generic (N : natural := 2);
    port (
        d    : in  std_logic_vector(3 downto 0);
        en   : in  std_logic;
        y    : out std_logic_vector(3 downto 0);
        z    : out std_logic_vector(3 downto 0);
        w    : out std_logic_vector(3 downto 0)
    );
end entity;

architecture rtl of read_back_fields is
    type word_t is record
        hi    : std_logic;
        lo    : std_logic;
        data  : std_logic_vector(3 downto 0);
        extra : std_logic_vector(7 downto 0);
    end record;
    signal r, s, q : word_t;
    signal v : std_logic_vector(3 downto 0);
begin
    by_field : process (all) begin
        r.hi <= en;
        r.lo <= d(0);
        r.data <= d;
        r.extra <= d & d;
        r.data(N - 1 downto 0) <= (others => '0');
        if r.lo = '1' then
            r.data(3) <= r.hi;
        end if;
        y <= r.data;
    end process;

    by_whole : process (all) begin
        s.hi <= d(1);
        s.lo <= en;
        s.data <= d;
        s.extra <= d & d;
        q <= s;
        if s.hi = '1' then
            s.data(0) <= en;
        end if;
    end process;
    w <= q.data(3 downto 1) & q.hi;

    fill : process (all) begin
        v <= d;
        v(N - 1 downto 0) <= (others => '0');
        z <= v;
        if v(0) = '1' then
            z(0) <= en;
        end if;
    end process;
end architecture;
