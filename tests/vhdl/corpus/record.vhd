entity rec is
    port (
        valid_in  : in  std_logic;
        data_in   : in  std_logic_vector(7 downto 0);
        valid_out : out std_logic;
        data_out  : out std_logic_vector(7 downto 0)
    );
end entity rec;

architecture rtl of rec is
    type bus_t is record
        valid : std_logic;
        data  : std_logic_vector(7 downto 0);
    end record;
    signal ctrl : bus_t;
begin
    ctrl.valid <= valid_in;
    ctrl.data <= data_in;
    valid_out <= ctrl.valid;
    data_out <= ctrl.data;
end architecture rtl;
