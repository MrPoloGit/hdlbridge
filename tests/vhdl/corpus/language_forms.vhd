library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity language_forms is
    generic (
        WIDTH : natural := 6;
        KEY   : std_logic_vector(3 downto 0) := "1001"
    );
    port (
        sel    : in  std_logic_vector(1 downto 0);
        d      : in  std_logic_vector(WIDTH-1 downto 0);
        high   : in  std_logic_vector(7 downto 4);
        amount : in  std_logic_vector(1 downto 0);
        picked : out std_logic_vector(3 downto 0);
        parity : out std_logic;
        any_d  : out std_logic;
        first  : out std_logic_vector(2 downto 0);
        spun   : out std_logic_vector(3 downto 0);
        top    : out std_logic_vector(1 downto 0);
        single : out std_logic;
        onehot : out std_logic_vector(3 downto 0);
        keyed  : out std_logic_vector(3 downto 0);
        msb    : out std_logic;
        lead   : out std_logic_vector(2 downto 0);
        folded : out std_logic_vector(3 downto 0)
    );
end entity language_forms;

architecture rtl of language_forms is
    type table_t is array (3 downto 0) of std_logic_vector(3 downto 0);
    constant table_c : table_t := (0 => "0011", 1 => "0101", 2 => KEY, others => "1111");
    signal lone : std_logic_vector(0 downto 0);

    function any_f(x : std_logic_vector) return std_logic is
        variable r : std_logic := '0';
    begin
        for i in x'range loop
            r := r or x(i);
        end loop;
        return r;
    end function;

    -- Both depend on 'range running from the leftmost element.
    function leading_f(x : std_logic_vector) return natural is
        variable n : natural range 0 to 7 := 0;
    begin
        for i in x'range loop
            exit when x(i) = '1';
            n := n + 1;
        end loop;
        return n;
    end function;

    function shift_in_f(x : std_logic_vector) return std_logic_vector is
        variable r : std_logic_vector(3 downto 0) := "0000";
    begin
        for i in x'range loop
            r := r(2 downto 0) & (x(i) xor r(3));
        end loop;
        return r;
    end function;

    function onehot_f(s : std_logic_vector(1 downto 0)) return std_logic_vector is
        variable r : std_logic_vector(3 downto 0);
    begin
        r := (others => '0');
        r(to_integer(unsigned(s))) := '1';
        return r;
    end function;
begin
    with sel select picked <=
        table_c(0) when "00",
        table_c(1) when "01",
        table_c(2) when "10",
        table_c(3) when others;

    any_d <= any_f(d);
    spun <= std_logic_vector(rotate_left(unsigned(high), to_integer(unsigned(amount))));
    top <= high(high'left downto high'left - 1);
    lone(0) <= high(4);
    single <= lone(0);
    onehot <= onehot_f(sel);
    keyed <= KEY xor high(7 downto 4);
    msb <= d(d'left);
    lead <= std_logic_vector(to_unsigned(leading_f(high), 3));
    folded <= shift_in_f(d);

    count: process (d)
        variable n : unsigned(2 downto 0);
        variable odd : std_logic;
    begin
        n := "000";
        for i in 0 to WIDTH-1 loop
            exit when d(i) = '1';
            n := n + 1;
        end loop;
        first <= std_logic_vector(n);

        odd := '0';
        for i in WIDTH-1 downto 0 loop
            next when d(i) = '0';
            odd := not odd;
        end loop;
        parity <= odd;
    end process;

    -- pragma translate_off
    assert false report "simulation only" severity failure;
    -- pragma translate_on
end architecture rtl;
